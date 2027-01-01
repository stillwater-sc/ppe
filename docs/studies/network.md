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

![Round trip and stream bandwidth against message size on six machines](../img/studies/network.svg)

*Figure 1. Round trip (left) and one-way stream (right) over loopback. Lines are medians of
three runs, and bands show the range. The 64 KiB streams of Table 1 are not drawn: the connection
test times them differently, with separate sender threads.*

| Machine | Round trip, 64 B | Round trip, 256 KiB | 1 connection | 8 connections | 16 connections |
|---|---|---|---|---|---|
| i7 | 41.6 [27.8-47.0] us | 58.6 [55.5-58.7] us | 6.30 [5.46-7.50] GB/s | 23.0 [15.2-24.8] GB/s | 16.0 [12.8-18.1] GB/s |
| Ryzen 7 | 57.1 [53.4-57.6] us | 126 [110-139] us | 2.12 [2.10-2.16] GB/s | 13.3 [9.87-14.4] GB/s | 12.4 [11.3-13.2] GB/s |
| Ryzen 9 | 62.8 [62.4-64.6] us | 118 [116-119] us | 2.42 [2.18-2.44] GB/s | 12.0 [11.9-13.8] GB/s | 16.4 [11.4-17.5] GB/s |
| Jetson | 33.1 [30.0-33.7] us | 202 [201-203] us | 2.60 [2.59-2.61] GB/s | 6.04 [5.38-6.16] GB/s | 5.50 [4.75-5.52] GB/s |
| VENTUNO Q | 50.2 [41.5-55.7] us | 527 [270-569] us | 1.17 [1.10-1.39] GB/s | 2.65 [2.54-3.25] GB/s | 3.62 [3.32-3.76] GB/s |
| Mac mini | 32.0 [29.7-34.1] us | 62.6 [61.4-63.0] us | 12.2 [11.9-12.3] GB/s | 13.1 [11.9-13.2] GB/s | 11.3 [11.3-11.4] GB/s |

*Table 1. Median and range of three runs. The connection columns give the total bandwidth of all
streams, with 64 KiB messages.*

**Round trip.** Up to 4 KiB, the size of a message hardly changes the round trip on the Ryzens,
the Jetson and the VENTUNO Q. The cost is per message, not per byte. At 256 KiB the round trip takes about twice as
long on the Ryzens, six times on the Jetson and about ten times on the VENTUNO Q. On the i7 and the Mac
mini the smallest message was the slow one: 42 us against 11 us for 4 KiB on the i7, and 32 against 16
on the Mac mini. It is also the first one measured, but the cause is not known.

**Streams.** Bandwidth grows several hundredfold from 64-byte to 256 KiB messages, for the same
reason. On the VENTUNO Q it grows about thirtyfold.

**Connections.** Eight connections move 2.3 times as much as one on the Jetson and the
VENTUNO Q, 3.6 times on the i7, and 5 to 6 times on the Ryzens. Sixteen bring a gain that exceeds the
variation between runs only on the VENTUNO Q. The Mac mini is the exception: one connection already
moves 12.2 GB/s, two reach its highest figure, 17.1 GB/s, and more bring it down again.
With a client and a server thread per connection, 16 connections need 32 threads, more than any
of these processors has.

## Conclusions

1. Combine small messages. Sending 4 KiB costs about the same as sending 64 bytes.
2. Use several connections for bulk transfers on one host, but no more than about eight on most of
   these machines. On the Mac mini, use one or two.
3. TCP between two programs on one host costs 10 to 65 us per round trip for messages up
   to 4 KiB. That is the time of a hundred or more main-memory accesses, so programs that often
   exchange small pieces of data should share memory instead.

## Limitations

- **Loopback never reaches a network adapter.** These figures say nothing about a cable,
  a switch or an adapter. The program can measure between two machines (`--server` and
  `--connect`), but that has not been done for this report.
- Client and server share one processor, so they compete for its cores. On the i7, the VENTUNO Q and the
  Mac mini, which have two kinds of core, the system chose which ones ran them.
