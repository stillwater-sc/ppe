# Network

**Program:** [`app_network_hierarchy`](../tools/network-hierarchy.md)

## Goal

Measure how message size and the number of connections affect the delay and the throughput of
TCP.

The network is the outermost level a program can fetch data from. Each message carries a
fixed cost, so small messages waste most of the available speed. This study measures that
cost inside one machine. It gives the best case for programs that talk to each other over
TCP on one host, and a baseline for later measurements between hosts.

## Method

The program starts a server thread and connects to it over the loopback address 127.0.0.1.
It measures

1. **the round trip:** a message goes to the server and back, 1,000 times in a row, for
   sizes from 64 bytes to 256 KiB;
2. **the stream:** messages of the same sizes sent one way as fast as possible;
3. **several streams at once:** 1 to 16 connections with 64 KiB messages, each with its own
   server thread.

Nagle's algorithm is switched off (`TCP_NODELAY`). It holds back small messages until earlier
ones are acknowledged, and would add a timer's delay to the result.

```bash
./build-release/applications/app_network_hierarchy --conns 16
```

The programs were not pinned to cores. On the Ryzens they ran inside WSL2, so the figures
there describe the network stack of a virtual machine.

## Results

![Round trip and stream bandwidth against message size on four machines](../img/studies/network.svg)

*Figure 1. Round trip (left) and one-way stream (right) over loopback. Lines are medians of
three runs, and bands show the range. The 64 KiB streams of Table 1 are not drawn: the connection
test times them differently, with separate sender threads.*

| Machine | Round trip, 64 B | Round trip, 256 KiB | 1 connection | 8 connections | 16 connections |
|---|---|---|---|---|---|
| i7 | 41.6 [27.8-47.0] us | 58.6 [55.5-58.7] us | 6.30 [5.46-7.50] GB/s | 23.0 [15.2-24.8] GB/s | 16.0 [12.8-18.1] GB/s |
| Ryzen 7 | 57.1 [53.4-57.6] us | 126 [110-139] us | 2.12 [2.10-2.16] GB/s | 13.3 [9.87-14.4] GB/s | 12.4 [11.3-13.2] GB/s |
| Ryzen 9 | 62.8 [62.4-64.6] us | 118 [116-119] us | 2.42 [2.18-2.44] GB/s | 12.0 [11.9-13.8] GB/s | 16.4 [11.4-17.5] GB/s |
| Jetson | 33.1 [30.0-33.7] us | 202 [201-203] us | 2.60 [2.59-2.61] GB/s | 6.04 [5.38-6.16] GB/s | 5.50 [4.75-5.52] GB/s |

*Table 1. Median and range of three runs. The connection columns give the total bandwidth of all
streams, with 64 KiB messages.*

**Round trip.** Up to 4 KiB, the size of a message hardly changes the round trip on the Ryzens and
the Jetson. The cost is per message, not per byte. At 256 KiB the round trip takes about twice as
long on the Ryzens and six times as long on the Jetson. On the i7 the smallest message was the
slow one, at 42 us against 11 us for 4 KiB. The cause is not known.

**Streams.** Bandwidth grows several hundredfold from 64-byte to 256 KiB messages, for the same
reason.

**Connections.** Eight connections move 2.3 times as much as one on the Jetson, 3.6 times on the
i7, and 5 to 6 times on the Ryzens. Sixteen bring no gain that exceeds the variation between runs.
With a client and a server thread per connection, 16 connections need 32 threads, more than any
of these processors has.

## Conclusions

1. Combine small messages. Sending 4 KiB costs about the same as sending 64 bytes.
2. Use several connections for bulk transfers on one host, but no more than about eight on these
   machines.
3. TCP between two programs on one host costs 10 to 65 us per round trip for messages up
   to 4 KiB. That is the time of a hundred or more main-memory accesses, so programs that often
   exchange small pieces of data should share memory instead.

## Limitations

- **Loopback never reaches a network adapter.** These figures say nothing about a cable,
  a switch or an adapter. The program can measure between two machines (`--server` and
  `--connect`), but that has not been done for this report.
- Client and server share one processor, so they compete for its cores.
