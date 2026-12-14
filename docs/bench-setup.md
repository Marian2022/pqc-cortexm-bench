# Bench host setup - changes made outside this repository

Measurements depend on host state that git cannot track: adapter addressing,
firewall rules, installed tools. This file records every such change, why it
was made, and how to undo it, so the bench can be rebuilt on another machine
and left clean afterwards. It feeds the reproducibility appendix (WBS T4.3.1).

Host: the development PC - Windows 10 Pro when this was first set up, Windows 11
Pro since an in-place upgrade on 2026-10-21 (see change 5).
Board: NUCLEO-H753ZI, connected by a direct Ethernet cable.
First applied: 2026-08-24.

## Why a direct cable

The board and PC are wired point to point rather than through the site LAN.
A dedicated link removes DHCP lease timing, switch queuing and other stations'
traffic from every measurement. Transport round-trip figures from this link are
subtracted from later handshake latency (WBS T5.1.4), so their stability
matters more than the convenience of plugging into the existing network.

The PC keeps its normal connectivity: when this was set up the LAN was a
different adapter ("Ethernet 2", DHCP) and Wi-Fi was untouched. Only the
otherwise-unused "Ethernet" adapter is repurposed. As of 2026-10-21 Windows
lists a single wired adapter ("Ethernet", Realtek PCIe GbE) and the PC's own
connectivity is Wi-Fi.

## Changes applied to the host

| # | Change | Why |
|---|---|---|
| 1 | "Ethernet" adapter: DHCP disabled | No DHCP server on a direct link; it would only stall boot |
| 2 | "Ethernet" adapter: static 192.168.1.100 | Same subnet as the board's static address |
| 3 | Firewall: inbound TCP 5001 allowed | The board opens the connection, so its SYN arrives inbound and the Public profile drops it by default |
| 4 | Firewall: inbound BLOCK rules for python removed | Windows auto-creates a block rule when a firewall prompt is dismissed, and block beats allow - so change 3 alone cannot take effect while one exists |
| 5 | Not chosen - recorded because it happened: Windows 11 in-place upgrade (2026-10-21) replaced the "Ethernet" driver with Microsoft's generic `rtcx21x64.sys` 1.0.0.14 (2017); Realtek's own driver 10.80.20.407 (2026-04-07) was then installed | Changes 1-3 survived the upgrade. It falls inside the 2026-10-21..28 outage (see Troubleshooting); whether it caused it was not established |

Check the driver after any Windows update:

```powershell
Get-NetAdapter -Name "Ethernet" | Select-Object DriverVersion, DriverDate, DriverProvider
# Realtek's power-saving options; "Green Ethernet" and "Gigabit Lite" read Enabled on 2026-10-22
Get-NetAdapterAdvancedProperty -Name "Ethernet" |
  Where-Object DisplayName -match 'Green|Lite|Energy|Power' | Select-Object DisplayName, DisplayValue
```

Commands, all from an Administrator PowerShell:

```powershell
# 1 + 2 - addressing
Set-NetIPInterface -InterfaceAlias "Ethernet" -Dhcp Disabled
New-NetIPAddress -InterfaceAlias "Ethernet" -IPAddress 192.168.1.100 -PrefixLength 24

# 3 - firewall: allow the echo server's port
New-NetFirewallRule -DisplayName "PQC bench echo server" -Direction Inbound `
    -Protocol TCP -LocalPort 5001 -Action Allow -Profile Any

# 4 - firewall: clear any auto-created BLOCK rule for python, which would
#     override the allow rule above. Inspect first:
Get-NetFirewallRule -Direction Inbound -Action Block -Enabled True |
  Where-Object { $_ | Get-NetFirewallApplicationFilter |
                 Where-Object { $_.Program -like '*python*' } } |
  Select-Object DisplayName, Profile, Action

#     then remove:
Get-NetFirewallRule -Direction Inbound -Action Block -Enabled True |
  Where-Object { $_ | Get-NetFirewallApplicationFilter |
                 Where-Object { $_.Program -like '*python*' } } |
  Remove-NetFirewallRule
```

Note: the address as first applied ended up with PrefixLength 16 rather than
24. It still works, because a /16 contains 192.168.1.50, but it is asymmetric
with the board's /24. Re-applying with -PrefixLength 24 tidies it.

## Reverting

```powershell
Remove-NetFirewallRule -DisplayName "PQC bench echo server"
Remove-NetIPAddress -InterfaceAlias "Ethernet" -IPAddress 192.168.1.100 -Confirm:$false
Set-NetIPInterface -InterfaceAlias "Ethernet" -Dhcp Enabled
```

The adapter returns to its previous state (an APIPA 169.254.x.x address, since
nothing on a direct link serves DHCP).

Change 4 is NOT restorable, and does not need to be. Those block rules were
generated automatically by Windows when a firewall prompt was dismissed; they
are not part of any deliberate security policy. If one is ever wanted again,
dismissing the prompt for that program recreates it. The only lasting effect of
removing them is that python is no longer pre-emptively blocked from accepting
inbound connections - which is what change 3 was asking for in the first place.

If the machine is to be left exactly as found, also disable or delete the rule
from change 3 rather than leaving an open inbound port behind.

## Device side (tracked in git, listed here for completeness)

`conf/net.conf` - static addressing, so the device needs no DHCP server:

```
CONFIG_NET_CONFIG_MY_IPV4_ADDR="192.168.1.50"
CONFIG_NET_CONFIG_MY_IPV4_NETMASK="255.255.255.0"
CONFIG_NET_CONFIG_MY_IPV4_GW="192.168.1.1"
```

The peer address is compiled in, not configured at run time:

```powershell
west build -b nucleo_h753zi . -d build\net -p always -- `
    -DIMAGE=net-test "-DPEER_IP=192.168.1.100"
```

QUOTE the PEER_IP argument. PowerShell parses an unquoted
`-DPEER_IP=192.168.1.100` as two tokens - it reads `192.168` as a numeric
literal - and the address silently becomes `192`. CMake now rejects a
non-dotted-quad value at configure time rather than letting it reach a flash.

## Verifying the link

Run in order; each step isolates one layer.

```powershell
# 1. addressing is what you think it is
Get-NetIPAddress -InterfaceAlias "Ethernet" -AddressFamily IPv4

# 2. the adapter has a carrier (100 Mbps is correct - the H7 RMII PHY)
Get-NetAdapter -Name "Ethernet" | Select-Object Name,Status,LinkSpeed

# 3. L2 reaches the board: an entry here proves cable, PHY and addressing
Get-NetNeighbor -IPAddress 192.168.1.50

# 4. a server is bound - the echo server (transport rows) OR the handshake
#    server (handshake rows); both default to port 5001, so only one at a time
Get-NetTCPConnection -LocalPort 5001 -State Listen
```

Step 3 only works while the board's interface is UP. At boot the firmware
holds it administratively down (so the network stack is idle while crypto is
measured) until a transport/handshake row - or the `NET` command below - brings
it up. A board that was just reset answers nothing, not even ARP, by design.

## Network diagnostics (board side)

Any image with the `net` feature (`net-test`, `unified`, `handshake-test`)
has two console commands for this. Enter command mode (`CMD`) first.

```
NET                      # interface up and LEFT up, then a status block
PING 192.168.1.100 4     # ICMPv4 echo requests sent FROM the board
```

`NET` prints the address the stack actually applied, the interface's MAC
address (flagged if it is all-zero or multicast, which no peer accepts), the
admin/carrier state, and the Ethernet MAC's own hardware counters, read from
the MMC registers: `tx_good`, collisions, `rx_unicast_good`, `rx_crc_err`. After
`NET` the board answers `ping 192.168.1.50` from the PC until the next reset.

`PING` reports each reply or timeout, then how far those counters moved during
the ping. That is the line that matters:

| Replies | `tx_good` moved | Meaning |
|---|---|---|
| yes | yes | link fine end to end |
| none | yes, `rx_unicast` did not | frames leave the MCU and nothing comes back: look AFTER the MAC (PHY, RMII solder bridges, RJ45, cable) or at the peer |
| none | no | frames never reached the MAC: stack/driver side |

For a board that answers ping from boot, without any command, build with
`-DCONFIG_PQC_NET_HOLD_DOWN=n` (debugging only - the banner then warns that
crypto rows ran with the network stack active, so they are not comparable with
the published dataset).

## Troubleshooting, in the order symptoms appeared

- **`NET FAIL: bad peer address 192`** - the PowerShell quoting problem above.
- **`link up` but `connect()` fails** - "link up" only means the PHY negotiated
  with whatever is on the other end. It says nothing about the peer being
  reachable. Check the PC actually holds 192.168.1.100: an adapter left on DHCP
  falls back to an APIPA 169.254.x.x address with no route to the board.
- **ARP resolves but `connect()` still fails** - everything below TCP works and
  the firewall is dropping the inbound SYN. That is what changes 3 and 4 fix. A
  dismissed Windows firewall prompt leaves a *block* rule behind, which
  overrides any later allow rule; inspecting those needs an elevated shell.

The firmware prints `errno` and the elapsed time on a failed connect, and that
pair is the whole diagnosis - `rc=-1` on its own says nothing:

| errno | Timing | Meaning | Fix on |
|---|---|---|---|
| `ETIMEDOUT` (116) | seconds | SYN sent, no reply | the PC - firewall |
| `EHOSTUNREACH` (118) / `ENETUNREACH` (114) | immediate | ARP never resolved; peer looks off-subnet | the board - netmask |
| `ECONNREFUSED` (111) | immediate | Host reached, port closed | the server or port number |

Observed during bring-up on 2026-08-24: `errno=116 after 3000 ms`, with the
board reporting `ip=192.168.1.50 mask=255.255.255.0 gw=192.168.1.1`. Correct
addressing plus a timeout means the device side was complete and the packet was
being discarded at the host - which is what pointed at the block rule.

The same `errno=116` returned on 2026-10-21 and lasted until 2026-10-28, but
with a different signature - check for it before blaming the firewall:

```powershell
(Get-NetAdapterStatistics -Name "Ethernet").ReceivedBytes   # before and after a RUN
```

If that counter does not move while the board's `NET` / `PING` output shows
`tx_good` rising, nothing the board sends reaches the PC's adapter at all, so no
firewall rule is involved (switching the firewall off changed nothing). The
outage cleared without the cause being established; WBS.md "Network outage"
lists what was ruled out. Useful isolation step from that episode:
`../stm32-eth-echo` - a minimal stock-Zephyr app OUTSIDE this repo (not tracked
here) that brings the interface up at boot, answers ping and echoes TCP/UDP on
port 4242, with no code from this project. If it fails the same way, the
cause is not in this repo.

## If the host firewall cannot be made to cooperate

Reversing the roles removes the firewall from the picture entirely: Windows
blocks inbound connections by default but always permits outbound, so having
the BOARD listen and the PC connect needs no rule and no administrator rights.
The cost is that the device becomes the TLS server rather than the client,
which is a legitimate IoT arrangement but less common than device-to-cloud.
The measurements themselves are unaffected - same handshake, same bytes, same
cycles.

## Alternative if administrator rights are unavailable

Reverse the roles: have the board listen and the PC connect. Windows blocks
inbound connections by default but permits outbound, so no firewall rule is
needed. It costs the client/server arrangement that matches the eventual TLS
setup (device as client), and would have to be revisited when TLS arrives.

## Other host prerequisites

- Python virtualenv at `.venv` with `host/requirements.txt` installed
  (PySide6 only if the GUI is used).
- Zephyr SDK 1.0.1 at `C:/Users/Marian/zephyr-sdk-1.0.1`.
- `west init -l pqc-cortexm-bench` from the workspace topdir, then `west update`,
  which fetches the pinned zephyr, wolfssl and pqm4 trees beside this repo
  (T2 topology - see the README).
