/*******************************************************************************
 * File name:   command.c
 *
 * Description: Implementation of Command - console UART line reader and the
 *              command dispatcher described in command.h.
 *
 *              Input is polled (uart_poll_in), not interrupt-driven: the loop
 *              only runs between measurements, never inside a measured
 *              window, and polling needs no RX buffer, no extra thread and no
 *              interaction with the console driver's own configuration.
 *
 * SPDX-License-Identifier: Apache-2.0
 ******************************************************************************/

/************************ Includes ********************************************/

#include "command.h"

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "bench.h"
#include "image_features.h"

#if PQC_FEATURE_NET
#include "net_diag.h"
#endif

/************************ Defines *********************************************/

#define COMMAND_LINE_BYTES       96U
#define COMMAND_MAXIMUM_TOKENS   6U
#define COMMAND_POLL_INTERVAL_MS 1

#define COMMAND_ENTER_KEYWORD "CMD"

/* The host waits for this line (host/pqbench/session.py DONE_SENTINEL). */
#define COMMAND_DONE_SENTINEL "=== done ==="

#define COMMAND_ERROR_UNKNOWN_COMMAND  1
#define COMMAND_ERROR_UNKNOWN_PROVIDER 2
#define COMMAND_ERROR_PROVIDER_FAILED  3
#define COMMAND_ERROR_NO_ROWS          4
#define COMMAND_ERROR_KAT              5
#define COMMAND_ERROR_BAD_ARGUMENT     6
#define COMMAND_ERROR_NETWORK          7

#define COMMAND_DECIMAL_BASE 10

/************************ Types ***********************************************/

typedef enum {
   COMMAND_READ_LINE,   /* a complete line is in the buffer */
   COMMAND_READ_TIMEOUT /* the deadline passed first        */
} Command_ReadResult_t;

/************************ Private Variables ***********************************/

static const struct device *const command_console_device = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

static char command_line_buffer[COMMAND_LINE_BYTES];

/* Partial line kept across Command_PollEnterRequest() calls: the poll returns
 * immediately when no character is waiting, so a "CMD" typed while a benchmark
 * row is running arrives one or two characters at a time. */
static char command_poll_buffer[COMMAND_LINE_BYTES];
static size_t command_poll_length;
static bool command_enter_requested;

/************************ Private Function Declarations ***********************/

static Command_ReadResult_t Command_ReadLine(int64_t deadline_ms);
static bool Command_PollEnterRequest(void);
static bool Command_TakeEnterRequest(void);
static size_t Command_Tokenize(char *const line, char *tokens[], size_t token_capacity);
static bool Command_ParseIterations(const char *const text, uint32_t *const value);
static void Command_Serve(const Command_Config_t *const config);
static void Command_HandleInfo(const Command_Config_t *const config);
static void Command_HandleMemory(void);
static void Command_HandleRun(const Command_Config_t *const config, char *tokens[], size_t token_count);
static void Command_PrintCell(const char *provider_name, const char *scheme_name, const char *operation_name,
                              void *user_context);
#if PQC_FEATURE_NET
static void Command_HandleNet(void);
static void Command_HandlePing(char *tokens[], size_t token_count);
#endif

/************************ Public Functions ************************************/

void Command_Run(const Command_Config_t *const config)
{
   int64_t deadline_ms;
   bool is_command_requested = false;

   if (config == NULL) {
      return;
   }

   if ((CONFIG_PQC_COMMAND_WAIT_MS == 0) || !device_is_ready(command_console_device)) {
      if (config->autorun != NULL) {
         config->autorun(0U);
      }
      printk("%s\n", COMMAND_DONE_SENTINEL);
      return;
   }

   printk("# ready: send %s within %u ms for command mode\n", COMMAND_ENTER_KEYWORD,
          (unsigned int)CONFIG_PQC_COMMAND_WAIT_MS);

   deadline_ms = k_uptime_get() + (int64_t)CONFIG_PQC_COMMAND_WAIT_MS;
   while (Command_ReadLine(deadline_ms) == COMMAND_READ_LINE) {
      if (strcmp(command_line_buffer, COMMAND_ENTER_KEYWORD) == 0) {
         is_command_requested = true;
         break;
      }
      /* Anything else in the window (line noise, a stale host
		 * command) is ignored rather than taken as a command. */
   }

   /* From here on the harness polls the console between rows, so a host that
	 * missed the window above can still interrupt the autorun instead of
	 * waiting minutes for it to finish. */
   Bench_SetInterruptPoll(Command_PollEnterRequest);

   if (is_command_requested) {
      Command_Serve(config);
   } else {
      printk("# autorun\n");
      if (config->autorun != NULL) {
         config->autorun(0U);
      }
      if (Command_TakeEnterRequest()) {
         printk("# autorun interrupted\n");
         Bench_ClearAbort();
         Command_Serve(config);
      }
   }

   /* Never return: after the autorun (or a BYE) keep listening, so a host
	 * can attach to a board that booted long ago without resetting it. The
	 * poll sleeps between characters, so an idle board costs almost nothing,
	 * and nothing is measured while it waits. */
   for (;;) {
      printk("%s\n", COMMAND_DONE_SENTINEL);
      printk("# idle: send %s for command mode\n", COMMAND_ENTER_KEYWORD);
      do {
         (void)Command_ReadLine(-1);
      } while (strcmp(command_line_buffer, COMMAND_ENTER_KEYWORD) != 0);
      Command_Serve(config);
   }
}

/************************ Private Functions ***********************************/

/* Read one line, ending at CR or LF, into command_line_buffer. Empty lines are
 * skipped; an over-long line is discarded whole so its tail cannot be
 * mistaken for a command. deadline_ms < 0 waits forever. */
static Command_ReadResult_t Command_ReadLine(int64_t deadline_ms)
{
   size_t length = 0U;
   bool is_overflowed = false;

   for (;;) {
      unsigned char received;

      if (uart_poll_in(command_console_device, &received) != 0) {
         if ((deadline_ms >= 0) && (k_uptime_get() >= deadline_ms)) {
            return COMMAND_READ_TIMEOUT;
         }
         k_msleep(COMMAND_POLL_INTERVAL_MS);
         continue;
      }

      if ((received == (unsigned char)'\r') || (received == (unsigned char)'\n')) {
         if (is_overflowed) {
            printk("ERR %d line too long\n", COMMAND_ERROR_BAD_ARGUMENT);
            length = 0U;
            is_overflowed = false;
            continue;
         }
         if (length == 0U) {
            continue;
         }
         command_line_buffer[length] = '\0';
         return COMMAND_READ_LINE;
      }

      if (length < (sizeof(command_line_buffer) - 1U)) {
         command_line_buffer[length] = (char)received;
         length++;
      } else {
         is_overflowed = true;
      }
   }
}

/* Non-blocking: consume whatever the console has and report whether a complete
 * "CMD" line has arrived. Called by the bench harness between rows (never
 * inside a measured window), which is what lets a host interrupt a running
 * autorun instead of waiting minutes for it to finish. */
static bool Command_PollEnterRequest(void)
{
   unsigned char received;

   while (uart_poll_in(command_console_device, &received) == 0) {
      if ((received == (unsigned char)'\r') || (received == (unsigned char)'\n')) {
         command_poll_buffer[command_poll_length] = '\0';
         if (strcmp(command_poll_buffer, COMMAND_ENTER_KEYWORD) == 0) {
            command_enter_requested = true;
         }
         command_poll_length = 0U;
         continue;
      }
      if (command_poll_length < (sizeof(command_poll_buffer) - 1U)) {
         command_poll_buffer[command_poll_length] = (char)received;
         command_poll_length++;
      } else {
         /* Over-long line: drop it whole rather than let its tail
			 * look like a command. */
         command_poll_length = 0U;
      }
   }
   return command_enter_requested;
}

/* Report and clear the request, so the caller acts on it exactly once. */
static bool Command_TakeEnterRequest(void)
{
   bool was_requested = command_enter_requested;

   command_enter_requested = false;
   command_poll_length = 0U;
   return was_requested;
}

static size_t Command_Tokenize(char *const line, char *tokens[], size_t token_capacity)
{
   size_t token_count = 0U;
   char *cursor = line;

   while ((*cursor != '\0') && (token_count < token_capacity)) {
      while (*cursor == ' ') {
         cursor++;
      }
      if (*cursor == '\0') {
         break;
      }
      tokens[token_count] = cursor;
      token_count++;
      while ((*cursor != ' ') && (*cursor != '\0')) {
         cursor++;
      }
      if (*cursor == ' ') {
         *cursor = '\0';
         cursor++;
      }
   }
   return token_count;
}

static bool Command_ParseIterations(const char *const text, uint32_t *const value)
{
   char *end = NULL;
   unsigned long parsed;

   if ((text == NULL) || (text[0] == '\0') || (text[0] == '-')) {
      return false;
   }
   parsed = strtoul(text, &end, COMMAND_DECIMAL_BASE);
   if ((end == NULL) || (*end != '\0') || (parsed > (unsigned long)UINT32_MAX)) {
      return false;
   }
   *value = (uint32_t)parsed;
   return true;
}

static void Command_Serve(const Command_Config_t *const config)
{
#if PQC_FEATURE_NET
   printk("# command mode: ID INFO MEM RUN ALL KAT NET PING BYE\n");
#else
   printk("# command mode: ID INFO MEM RUN ALL KAT BYE\n");
#endif
   printk("OK\n");

   for (;;) {
      char *tokens[COMMAND_MAXIMUM_TOKENS];
      size_t token_count;

      (void)Command_ReadLine(-1);
      printk("# cmd: %s\n", command_line_buffer);
      token_count = Command_Tokenize(command_line_buffer, tokens, ARRAY_SIZE(tokens));
      if (token_count == 0U) {
         continue;
      }

      if (strcmp(tokens[0], COMMAND_ENTER_KEYWORD) == 0) {
         /* A host retries CMD until the board answers, so repeats
			 * can still arrive once command mode has started:
			 * acknowledge them and do nothing. */
         printk("OK\n");
      } else if (strcmp(tokens[0], "ID") == 0) {
         printk("ID image=%s git=%s dirty=%d cc=%s\n", PQC_IMAGE_NAME, PQC_BUILD_GIT, PQC_BUILD_DIRTY, PQC_BUILD_CC);
         printk("OK\n");
      } else if (strcmp(tokens[0], "INFO") == 0) {
         Command_HandleInfo(config);
      } else if (strcmp(tokens[0], "MEM") == 0) {
         Command_HandleMemory();
      } else if (strcmp(tokens[0], "RUN") == 0) {
         Command_HandleRun(config, tokens, token_count);
      } else if (strcmp(tokens[0], "ALL") == 0) {
         uint32_t iterations = 0U;

         if ((token_count > 1U) && !Command_ParseIterations(tokens[1], &iterations)) {
            printk("ERR %d bad iteration count\n", COMMAND_ERROR_BAD_ARGUMENT);
         } else if (config->autorun != NULL) {
            config->autorun(iterations);
            /* Already in command mode, so an interrupt
				 * request only ends the sequence early. */
            (void)Command_TakeEnterRequest();
            Bench_ClearAbort();
            printk("OK\n");
         } else {
            printk("ERR %d nothing to run\n", COMMAND_ERROR_NO_ROWS);
         }
      } else if (strcmp(tokens[0], "KAT") == 0) {
         if (config->known_answer_tests == NULL) {
            printk("ERR %d no known-answer tests in this image\n", COMMAND_ERROR_KAT);
         } else {
            int rc = config->known_answer_tests();

            if (rc == 0) {
               printk("OK\n");
            } else {
               printk("ERR %d kat rc=%d\n", COMMAND_ERROR_KAT, rc);
            }
         }
#if PQC_FEATURE_NET
      } else if (strcmp(tokens[0], "NET") == 0) {
         Command_HandleNet();
      } else if (strcmp(tokens[0], "PING") == 0) {
         Command_HandlePing(tokens, token_count);
#endif
      } else if ((strcmp(tokens[0], "BYE") == 0) || (strcmp(tokens[0], "QUIT") == 0)) {
         printk("OK\n");
         return;
      } else {
         printk("ERR %d unknown command %s\n", COMMAND_ERROR_UNKNOWN_COMMAND, tokens[0]);
      }
   }
}

static void Command_HandleInfo(const Command_Config_t *const config)
{
   size_t index;

   Bench_PrintBoardConfiguration();
   Bench_PrintCsvHeader();
   for (index = 0U; index < config->provider_count; index++) {
      config->providers[index]->list_cells(Command_PrintCell, NULL);
   }
   printk("OK\n");
}

static void Command_PrintCell(const char *provider_name, const char *scheme_name, const char *operation_name,
                              void *user_context)
{
   ARG_UNUSED(user_context);
   printk("CELL,%s,%s,%s\n", provider_name, scheme_name, operation_name);
}

static void Command_HandleMemory(void)
{
#if defined(CONFIG_THREAD_STACK_INFO) && defined(CONFIG_INIT_STACKS)
   size_t unused_bytes = 0U;

   if (k_thread_stack_space_get(k_current_get(), &unused_bytes) == 0) {
      printk("MEM main_stack=%u stack_unused=%u\n", (unsigned int)CONFIG_MAIN_STACK_SIZE, (unsigned int)unused_bytes);
      printk("OK\n");
      return;
   }
#endif
   printk("MEM main_stack=%u stack_unused=unknown\n", (unsigned int)CONFIG_MAIN_STACK_SIZE);
   printk("OK\n");
}

static void Command_HandleRun(const Command_Config_t *const config, char *tokens[], size_t token_count)
{
   BenchProvider_Request_t request = {0};
   bool is_any_provider_matched = false;
   bool is_any_provider_failed = false;
   int rows = 0;
   size_t index;

   if ((token_count < 4U) || (token_count > 5U)) {
      printk("ERR %d usage: RUN <provider> <scheme> <op> [iters]\n", COMMAND_ERROR_BAD_ARGUMENT);
      return;
   }
   if ((token_count == 5U) && !Command_ParseIterations(tokens[4], &request.iteration_count)) {
      printk("ERR %d bad iteration count\n", COMMAND_ERROR_BAD_ARGUMENT);
      return;
   }
   request.scheme_filter = tokens[2];
   request.operation_filter = tokens[3];

   for (index = 0U; index < config->provider_count; index++) {
      const BenchProvider_t *const provider = config->providers[index];
      int provider_rows;

      if (!Bench_MatchesFilter(tokens[1], provider->name)) {
         continue;
      }
      is_any_provider_matched = true;
      provider_rows = provider->run(&request);
      if (provider_rows < 0) {
         is_any_provider_failed = true;
         printk("# provider %s failed to start rc=%d\n", provider->name, provider_rows);
      } else {
         rows += provider_rows;
      }
   }

   /* Already in command mode, so an interrupt request only ends this RUN
    * early. The latch MUST be cleared here as well as after ALL: the host
    * retries CMD until answered, the harness polls between iterations, so a
    * late retry arriving during a RUN would otherwise leave the latch set and
    * every later RUN or ALL in this session would measure nothing. */
   (void)Command_TakeEnterRequest();
   Bench_ClearAbort();

   if (!is_any_provider_matched) {
      printk("ERR %d unknown provider %s\n", COMMAND_ERROR_UNKNOWN_PROVIDER, tokens[1]);
   } else if ((rows == 0) && is_any_provider_failed) {
      printk("ERR %d provider failed to start\n", COMMAND_ERROR_PROVIDER_FAILED);
   } else if (rows == 0) {
      printk("ERR %d no rows (no matching cell, or its gate failed)\n", COMMAND_ERROR_NO_ROWS);
   } else {
      printk("OK rows=%d\n", rows);
   }
}

#if PQC_FEATURE_NET
/* NET: interface up (and left up), status and MAC counters. */
static void Command_HandleNet(void)
{
   if (NetDiag_ShowStatus() == 0) {
      printk("OK\n");
   } else {
      printk("ERR %d link did not come up\n", COMMAND_ERROR_NETWORK);
   }
}

/* PING <a.b.c.d> [count]: echo requests sent FROM the board. A run where
 * nothing answered is still OK - the replies/timeouts are the result; ERR is
 * reserved for a ping that could not be attempted at all. */
static void Command_HandlePing(char *tokens[], size_t token_count)
{
   uint32_t count = NET_DIAG_PING_DEFAULT_COUNT;
   int replies;

   if ((token_count < 2U) || (token_count > 3U)) {
      printk("ERR %d usage: PING <a.b.c.d> [count]\n", COMMAND_ERROR_BAD_ARGUMENT);
      return;
   }
   if ((token_count == 3U) &&
       (!Command_ParseIterations(tokens[2], &count) || (count == 0U) || (count > NET_DIAG_PING_MAXIMUM_COUNT))) {
      printk("ERR %d count must be 1..%u\n", COMMAND_ERROR_BAD_ARGUMENT, (unsigned int)NET_DIAG_PING_MAXIMUM_COUNT);
      return;
   }

   replies = NetDiag_Ping(tokens[1], count);
   if (replies < 0) {
      printk("ERR %d ping could not run rc=%d\n", COMMAND_ERROR_NETWORK, replies);
   } else {
      printk("OK replies=%d\n", replies);
   }
}
#endif
