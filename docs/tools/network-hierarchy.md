# app_network_hierarchy: what does the network deliver?

Measures round-trip time and bandwidth over TCP by message size and number of
connections, on one machine or between two.

## Why

A link's rated speed says little about small messages, where each one costs a system call,
headers and a wake-up. This shows how large a message must be to use the link, and whether
more connections help.

## Provenance

- [Phase 4](https://github.com/stillwater-sc/ppe/commit/72225a8), 2026-08-15: the last
  level in the series that starts with [`app_memory_hierarchy`](memory-hierarchy.md).
- `iperf3` and `netperf` are the usual tools for this. This one reports in the same form
  as the memory and storage levels, with the same provenance.

## What it measures

| Part | Method |
|---|---|
| `RTT (us)` | Sends a message, waits for it to come back |
| `stream GB/s` | Sends messages of that size without waiting |
| `conns` | 64 KiB messages over 1, 2, 4, 8 connections at once |

## How to use it

### One machine

```
$ app_network_hierarchy
target  : loopback 127.0.0.1:39899
tcp     : TCP_NODELAY set (Nagle disabled)

message            RTT (us)      stream GB/s
64 B                  63.68            0.013
512 B                 62.83            0.097
4 KiB                 63.00            0.548
32 KiB                69.52            1.872
256 KiB              131.36            3.612

Concurrent connections at 64 KiB messages:
conns        aggregate GB/s      vs 1 conn
1                     2.230          1.00x
2                     4.152          1.86x
4                     7.866          3.53x
8                    12.239          5.49x
```

**Reading it.** Round trips take about 63 us up to 4 KiB, so message size does not matter
there: the cost is per message. Bandwidth grows with message size for the same reason.
Loopback never touches a network card. It shows the limit of local TCP on this machine,
here inside WSL2.

### Two machines

```bash
app_network_hierarchy --server --bind 192.0.2.10      # on the first machine
app_network_hierarchy --connect 192.0.2.10 --csv link.csv   # on the second
```

Use the first machine's own address, and stop the server with Ctrl-C. Let TCP port 47654
through its firewall, or choose another with `--port`.

| Option | Use |
|---|---|
| `--mib N` | Data per bandwidth sample (default 64) |
| `--iters N` | Round trips per latency sample (default 1000) |
| `--conns N` | Most connections to try (default 8) |

## Limits

- **The server has no authentication** and by default listens on every interface. Use
  `--bind`, run it on a network you trust, and stop it when you are done.
- **IPv4 and TCP only.** `--connect` takes an address, not a host name.
