# Coding standard

Applies to every C file this project owns: `src/` and `modules/pqm4_glue/`.

It does NOT apply to `modules/pqc_core/src/`, which is vendored pqm4 kept
byte-identical to upstream (see `modules/pqc_core/UPSTREAM.md`). Reformatting
those files would destroy the provenance claim that makes the measurements
comparable with published pqm4 results.

## On MISRA

This code is **MISRA C:2012 informed, with documented deviations** - not
certified compliant, and the difference is worth stating plainly.

Full compliance is unattainable for firmware that touches memory-mapped
registers: reading the cycle counter at `0xE0001004` requires converting an
integer to a pointer, which Rule 11.4 forbids outright. Every embedded project
deviates there. What separates disciplined code from careless code is not the
absence of deviations but whether each one is deliberate, justified and
recorded.

Claiming "MISRA compliant" without a checker and a deviation record would be
false, so this document does the honest version instead.

### Rules adopted

| Rule | Requirement |
|---|---|
| Dir 4.6 | Fixed-width types (`uint32_t`, not `unsigned int`) for anything sized or measured |
| Dir 4.9 | Prefer functions to function-like macros |
| 8.7 / 8.8 | Anything not used outside its file is `static` |
| 8.13 | Pointer parameters are `const` unless written through |
| 10.1 / 10.3 | No implicit narrowing; conversions are explicit casts |
| 14.4 | Conditions are explicitly boolean - `if (x != 0)`, not `if (x)` |
| 15.6 | Braces on EVERY `if`, `else`, `for`, `while`, even one-liners |
| 16.3 | No fall-through in `switch` |
| 17.7 | Return values are used or explicitly discarded as `(void)` |
| 20.7 | Macro parameters parenthesised |
| - | No magic numbers: named constants with a stated origin |

### Deviations, with justification

| Rule | Deviation | Why |
|---|---|---|
| 11.4 | Integer-to-pointer casts for memory-mapped registers (DWT, SCB, DBGMCU, FLASH) | The only way to reach peripheral registers. Confined to clearly marked register blocks at the top of a file, never scattered through logic. |
| 17.1 | `printk()` is variadic | Zephyr's console API. Results have to leave the board somehow, and a non-variadic wrapper would add cost inside the measured region. |
| 15.5 | Multiple `return` statements | Guard clauses at the top of a function are easier to verify than a single-exit flag cascade. Advisory rule. |
| 21.6 | Standard I/O-like output | `printk()` is Zephyr's own, not `<stdio.h>`; the intent of the rule (no host I/O assumptions) is respected. |

Deviations belong in this table, not invented per file. Anything new gets added
here with its reason.

## File layout

Every `.c` file uses these banners, in this order. Sections that would be empty
are omitted rather than left as empty headings.

```c
/******************************************************************************
 * @file    bench.c
 * @brief   One-line statement of what this file is for.
 *
 * Longer explanation: the design decision a reader needs, and why. Not a
 * restatement of the code.
 *
 * SPDX-License-Identifier: Apache-2.0
 *****************************************************************************/

/*============================== INCLUDES ==================================*/
/*=============================== DEFINES ==================================*/
/*============================== TYPEDEFS ==================================*/
/*========================= STATIC VARIABLES ===============================*/
/*==================== STATIC FUNCTION PROTOTYPES ==========================*/
/*========================== PUBLIC FUNCTIONS ==============================*/
/*========================= STATIC FUNCTIONS ===============================*/
```

Headers (`.h`) use a shorter set:

```c
/*============================== INCLUDES ==================================*/
/*=============================== DEFINES ==================================*/
/*============================== TYPEDEFS ==================================*/
/*==================== PUBLIC FUNCTION PROTOTYPES ==========================*/
```

Include order inside the INCLUDES block, each group separated by a blank line:

1. The module's own header
2. C standard library
3. Zephyr
4. Project headers

## Formatting

- Tabs for indentation, 8-column tab stops (Zephyr's convention; this code is
  read alongside Zephyr sources).
- Lines wrap at 80 columns.
- `/* */` comments only, so a block can always be commented out.
- One declaration per line; no comma-chained declarators.
- Opening brace on its own line for functions, same line for everything else -
  again matching the surrounding Zephyr code.

## Naming

| Kind | Convention | Example |
|---|---|---|
| Function | `camelCase`, module prefix first | `benchRun()`, `benchConfigRead()` |
| Type | `PascalCase` | `BenchStats`, `BenchConfig` |
| Struct member | `camelCase` | `cyclesMedian`, `flashWaitStates` |
| Local variable | `camelCase`, spelled out | `sampleCount`, not `n` |
| File-scope static | `s_` + `camelCase` | `s_boardConfig` |
| Macro / constant | `UPPER_SNAKE` | `BENCH_MAX_SAMPLES` |

Names say what a thing IS. `cycleDelta` over `d`, `sampleCount` over `n`,
`unusedStackBytes` over `unused`. Single letters are acceptable only for a loop
index with an obvious range.

This diverges from the snake_case of Zephyr and pqm4, and that is deliberate:
this repository contains three bodies of code - ours, Zephyr's, and vendored
pqm4 - and a reader should be able to tell which one they are looking at
without checking the path.

### Names that must NOT be renamed

Some identifiers are fixed by an external contract. Renaming them breaks the
build or, worse, silently unlinks vendored code from its dependency:

| Identifier | Fixed by |
|---|---|
| `main` | C runtime |
| `randombytes` | pqm4 platform contract - vendored sources call it by name |
| `hal_setup`, `hal_send_str`, `hal_get_time` | pqm4 HAL contract |
| `crypto_kem_*`, `crypto_sign_*` | pqm4 API, and the generated rename headers |
| Zephyr and wolfSSL API calls | upstream libraries |

These keep their upstream spelling. The convention applies to code this project
owns and is free to name.

## Documentation

Every public function is documented at its **declaration** in the header, not
at the definition, so a reader of the API never has to open the `.c` file:

```c
/**
 * @brief   Run one operation `iters` times and record the distribution.
 *
 * @param   scheme  Scheme name as it should appear in the CSV row.
 * @param   iters   Iteration count; clamped to BENCH_MAX_SAMPLES.
 * @param   out     Filled with the aggregate statistics. Must not be NULL.
 *
 * @note    Interrupts are deliberately not locked - see the .c file.
 */
```

Comments explain **why**, never what. `i++; /* increment i */` is noise; a note
saying a counter is 32-bit and wraps is information.

## Checking it

Static analysis with the MISRA add-on, once the code is in shape:

```sh
cppcheck --addon=misra --enable=all --std=c11 src/ modules/pqm4_glue/
```

Expect hits on the deviations above; they are accepted, and anything else is a
finding to fix. The vendored tree is excluded.
