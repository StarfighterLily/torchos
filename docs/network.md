# Torch: the network

Networking in Torch is Plan 9's: the network is a file tree at `/net`, connections are directories made by opening a
`clone` file, and names like `tcp!example.com!http` are turned into addresses by a file server. On top of that, Torch
adds what makes your machines one system: pairing, sealed 9P links, and `import`, `export` and `carry`. Decisions
D9 (Torch's own TCP) and D10 (crypto libraries) are in [design.md](design.md).

## Layers

| Layer | Where | What |
|-|-|-|
| Ethernet drivers | Kernel, `drivers/` | virtio-net, Intel e1000/e1000e, Realtek RTL8139/8169, USB CDC-ECM/NCM (through `#u` and a user-mode driver) |
| `#l` | Kernel | Each interface as `/net/etherN/`: frames in and out by EtherType, statistics |
| `#I` | Kernel (`port/ip/`) | ARP, IPv4, ICMP, UDP, TCP; interfaces, routes, connections as files. IPv6 later |
| `cs`, `dns` | User mode | Names to addresses: the connection server and the DNS resolver, both file servers |
| `ipconfig` | User mode | DHCP, or static configuration, writing `/net/ipifc` |
| `listen` | User mode | Accepts calls on announced ports and runs a program for each |
| `tinderbox`, `seal` | User mode | Keys, pairing, and encrypted 9P between your machines |
| `hget`, `ping`, `dial`, `call`, `netstat`, `snoopy`, `timesync`, `ndbq`, `import`, `export`, `carry`... | User mode | The programs. (`call` is Plan 9's `con`, a name no file can have on Windows, where Torch is built) |

## `/net`

### Interfaces

`#l` gives each network card a directory. A connection to it filters frames by EtherType:

```
% ls /net/ether0
addr  clone  ctl  ifstats  stats
% cat /net/ether0/addr
525400123456
```

`#l` reads and writes don't need the big lock. A driver gives it an `Ether` (`include/net.h`): its kernel process
hands each frame received to `etheriq`, and its `transmit`, called by whoever has put a frame on the queue, takes as
many as the card has room for. A packet is a `Block`, one allocation with room in front for every layer's header.

A card's driver can be a program, as USB's is: whoever opens `/net/nic` and writes a name and an address to it (`etherU0 525400123457`)
is the driver of that interface. Each write after that is a frame the card received, each read one for it to send, and `link up` or `link down`
goes to the interface's `ctl`. When it's closed the interface stays, its link down and its conversations failing, until
a driver of that name comes again: `#I` may have it bound, and the next adapter is probably the same one.

`#I` configures IP on top. An interface is made by `clone` and set up through its `ctl`, which reads back as the
commands that set it up (principle 4):

```
% cat /net/ipifc/1/ctl
bind ether /net/ether0
add 10.0.2.15 255.255.255.0
mtu 1500
% cat /net/iproute
add 0.0.0.0 0.0.0.0 10.0.2.2
add 10.0.2.0 255.255.255.0 10.0.2.15
% cat /net/arp
# 10.0.2.2 525400123502 ether0 ok
```

### Connections

Each protocol is a directory of connections ("conversations"). To call out (Plan 9's protocol exactly):

1. Open `/net/tcp/clone`. Reading it gives the connection's number, N; the open file is `/net/tcp/N/ctl`.
2. Write `connect 93.184.215.14!80` to it.
3. Open `/net/tcp/N/data` and read and write the stream.

To take calls: write `announce *!564` to a new connection's `ctl`, then open `/net/tcp/N/listen`, which blocks
until a call comes and returns the `ctl` of a new connection for it. Each connection's `local`, `remote` and `status`
files say where it goes and what state it's in. The library's `dial`, `announce`, `listen` and `accept` do these
steps.

A `ctl` opened through `clone` or `listen` reads as the number; opened by its name it reads, by principle 4, as the
commands that make the conversation what it is (`connect 93.184.215.14!80 50123`, `ttl 64`, `nagle on`...). Written
back, `connect` and `announce` of what's already so do nothing. A conversation goes when nobody has any of its files
open and its protocol has done with it: TCP keeps one until what was written has been acknowledged and then, if it
closed first, for a minute (Time_wait), its buffers given back. Each protocol has at most 1,024; one more takes the place of
the oldest in Time_wait, and if there's none fails. 64 calls wait to be taken by `listen`; a SYN past them drops
the oldest that hasn't been answered, or itself.

A conversation its program has closed with something still to send has two minutes to send some of it before it's
given up, and goes, like one in Time_wait, when the slot is wanted.

There's no half-close, as in Plan 9: closing the last file ends both directions, and if something received was never read, or comes
after, the other end gets a reset, as RFC 9293 has it.

UDP connections are the same, with `headers` written to the `ctl` for a server that wants each datagram's source.
`/net/icmp` does pings: what's written to its `data` is an echo request, what's read the answers and errors about it.

### Names: `cs` and `dns`

`dial("tcp!example.com!https")` writes the dial string to `/net/cs`, the **connection server**, which reads back
`/net/tcp/clone 93.184.215.14!443` (one line per address to try). `cs` knows service names from `/lib/ndb/common`
(`http 80`, `https 443`, `9fs 564`, `torch 17019`...), machines from `/lib/ndb/local` and the network's DHCP answer,
and asks `dns` for the rest. `dns` is a caching resolver mounted at `/net/dns`: write `example.com ip`, read the
answers. It asks the servers DHCP named, which do the looking; it doesn't walk from the root. Both are file servers
started by `/lib/startup`, `dns` first, so that `cs`'s namespace has it. `ndbq` asks either by hand. A query is worked
on by a process of its own (lib9p's `srvwork`), so that one name nobody answers for holds up no other.

`/lib/ndb/local` holds what the owner wants named:

```
sys=laptop  ip=192.168.1.40
sys=phone   ether=a4c1389e0011
```

## Configuring

`ipconfig` (run by `/lib/startup` for each Ethernet interface, in the background) does DHCP: discovers, requests, writes the
address, route and DNS servers (these to `/net/ndb`), and renews in the background. It speaks DHCP in frames, through `#l`: the IP stack
needn't be able to send from an address it hasn't got, and one interface's has nothing to do with another's. `ipconfig -s 192.168.1.40/24 -g 192.168.1.1` sets a
static address, `-u` takes whatever there is away, and `-w` waits until there's one. Since the interface and route files read back as commands, a working configuration can be saved
(`cat /net/ipifc/1/ctl` and `/net/iproute`, each to a file of its own) and replayed: the first to a new interface's `ctl`.

`timesync` sets the clock by SNTP once the network is up, writing `/dev/time` as a second begins; machines without a battery-backed clock
(phones under Torch, sometimes) depend on it.

## The IP stack

`#I` is written for Torch (D9) in `kernel/port/ip/`: `devip.c` (the files), `ipifc.c` (interfaces and routes), `arp.c`,
`ip.c`, `icmp.c`, `udp.c`, `tcp.c` (TCP's conversations) over `tcb.c` (its engine), `netlog.c`.

**One lock**, `iplock`, is held by whoever is in the stack: the card's process bringing a frame in, a process that
reads or writes, the timers' process. It's a `QLock`, so there's no interrupt off for a checksum, but nothing waits while it's held, and user memory is never
touched with it: what's written is copied into the kernel first, and what's read is copied out after, into or out of TCP's own buffers by the
one reader and one writer a conversation lets in at a time. None of it needs the big lock. Finer ones when measurement asks.
A packet to ourselves is queued for the loopback's process, so the stack is never entered from inside itself. The two processes (`kiploop`,
`kiptimer`) are made when a conversation is first opened.

**The engine** is one end of one connection: segments and the program's reads and writes go in, segments come out
through a function its caller provides, and time is a number it's given. `make hosttest` runs two of them against
each other over a simulated wire (`tests/host/tcptest.c`), thousands of rounds: loss, repeats, reordering, a slow or stopped reader, a
shared rate with a queue, the other end vanishing, memory refused, forged segments that must do no harm, and any segments at all.


| | |
|-|-|
| ARP | 256 entries, the longest silent giving way; four tries a second apart, up to 8 packets waiting; asked again after five minutes; a gratuitous one when an address is added |
| IPv4 | Never forwards (Torch isn't a router). Fragments put together, 32 packets and 256 KB at most, for 30 seconds; ones that overlap drop the packet. Checksums in software |
| ICMP | Echo, unreachable, time exceeded; answers are rate limited. An unreachable about a TCP segment is believed only if the segment's number is one that's out (RFC 5927), and ends only a call being made; "fragmentation needed" makes segments smaller |
| UDP | Ports, checksums, `headers` mode |
| TCP | RFC 9293: the state machine, retransmission with RTT estimation (RFC 6298), slow start and congestion avoidance (NewReno), fast retransmit and recovery, limited transmit, window scaling, timestamps and PAWS (RFC 7323), challenge ACKs (RFC 5961), numbers that can't be guessed (RFC 6528); SACK later; keepalives off unless asked. Each way has a ring buffer, 64 KB, doubled up to 1 MB when it's what holds the transfer back; what comes out of order goes straight to its place in the ring (32 pieces), so an end that sends a byte at a time costs no more. The buffers count against the machine's commit |
| Loopback | `/net/ipifc` has a loopback interface for 127.0.0.1 |
| IPv6 | Later: the files and dial strings already allow it, as Plan 9's did |

A card's process that has had 64 frames and finds more lets the programs that compute have their turn (`etherturn`): a flood slows the machine, but doesn't
stop it. What waits to be read is bounded and committed: 256 KB a UDP or ICMP conversation and a conversation of `#l`'s, 1 MB of packets to ourselves.

One thing is done otherwise than RFC 9293: the window is taken from a segment that acknowledges more, whatever its sequence number (a retransmission's
is old), where the RFC looks at the sequence number first. By its rule an old window stays with a newer `SND.UNA`, and its end is past what was ever offered.

Testing: QEMU's user networking and VirtualBox's NAT are the first peers; then a Linux host on a bridged or host-only
network, with `iperf3`-style transfers (a Torch `tcptest`), packet captures (`snoopy` on Torch, Wireshark on the host)
and fault injection in `#l` (an interface's `ctl` takes `drop 1%`, `reorder 1%`, `dup 1%`, each way, for tests only). `nettest` checks
the files themselves through the loopback.

## TLS

`tlsclient` (a library and a program) wraps a connection in TLS 1.2 using BearSSL (D10): `hget https://...` uses it.
Root certificates are a file, `/lib/tls/roots`, updated by copying a newer one. TLS 1.3 waits for BearSSL or another
small library to provide it. There's no TLS server in the first versions.

## Your machines as one system

### What travels

Any file tree can be **exported** over a network connection as a 9P server, and **imported** into a namespace on the
other side. It's Plan 9's `exportfs` and `import`. A Torch machine's `/dev` exported is its screen, keyboard, mouse,
audio and power; its `/proc` is its processes; its `/net` is its network, so a machine can use another's connection
to the outside. Everything is a file, so everything travels.

| Command | |
|-|-|
| `import [-a\|-b\|-c] machine remotepath localpath` | Mounts `remotepath` of `machine` at `localpath` |
| `export` | Run by `listen` for each sealed call: serves the caller the namespace `/lib/export/NAME` describes for that peer, or refuses |
| `carry machine [cmd]` | Runs `cmd` (or rc) on `machine` with this terminal's `/dev/cons`, `/dev/kbd`, `/dev/mouse` and, under Lantern, this window, imported there: the program runs over there and talks to you here (Plan 9's `cpu`). "Carry the torch" |
| `pair [machine\|address]` | Introduces two machines (below) |

### Pairing

Two of your machines can't talk until they've been **paired**, once. Pairing makes each one remember the other's
public key and name. There's no central server, no account, and no certificate authority: you are the authority,
standing between the two screens.

1. Each machine has a long-term X25519 key pair, made at install (or first boot) and kept by Tinderbox in
   `/adm/keys/machine`, encrypted under a key derived from the owner's passphrase with Argon2 (D10). With no
   passphrase set, it's stored in the clear and the machine is only as safe as its disk.
2. `pair` on both machines (on the same LAN they find each other by a UDP broadcast on port 17019; otherwise one is given
   the other's address). They run a Noise `XX` handshake: each learns the other's public key, and both derive the same
   handshake hash.
3. Both screens show six digits taken from the handshake hash. If they match, the owner types `yes` on both. A
   machine in the middle would have made two different handshakes, and the digits would differ.
4. Each saves the other's name and public key in `/adm/keys/peers`, and the export profile to give it
   (`/lib/export/default` unless told otherwise).

`pair -l` lists peers; `pair -d phone` forgets one, and its next call is refused.

### Sealed links

Every call between paired machines, to TCP port 17019 (`torch` in `ndb`), is **sealed**:

1. A Noise `KK` handshake (both static keys already known): mutual authentication and fresh session keys in one round
   trip. An unknown key is refused before any 9P is read.
2. Then records: a 2-byte length, ChaCha20-Poly1305 ciphertext and tag, with a counter nonce per direction. Records
   carry the 9P messages; a record that fails authentication ends the connection.
3. The first plaintext is a line naming the service (`export /dev`, `carry`, `ash`), then 9P or the service's own
   protocol.

`seal` does this in user mode: `import` and `carry` dial, start `seal`, and mount the plaintext end of a pipe; on the
answering side, `listen` runs `seal -s`, which runs the service on the other end. The cost is a pipe hop and a copy
per message; if that shows up in `#k/prof`, sealing moves into the kernel as a protocol device, as Plan 9's TLS
device did.

### What a peer sees

`/lib/export/NAME` is a namespace file, the same language as `/lib/namespace`, built in a clean namespace for each
call from that peer. The default:

```
# /lib/export/default: what a paired machine may use.
bind '#c' /dev
bind -a '#m' /dev
bind -a '#v' /dev
bind -a '#A' /dev
bind -a '#P' /dev
bind '#p' /proc
bind /home /home
bind /n/ash /n/ash
```

A profile can bind less (`/lib/export/backup`: only what Ash needs) and set `devmask` and `nomount` as a sandbox does
([files.md](files.md)). A peer can never see more than its profile, whatever it asks for.

### What it's for

- **The phone's screen and the laptop's keyboard**: `carry phone` from the laptop, or `import phone /dev /n/phone`
  and read its battery, play a sound on it, draw on its screen.
- **One home**: the laptop exports `/home`; the phone imports it at `/n/laptop/home` when on the same network.
- **Backups**: the phone runs `ash snap -r laptop` nightly; its snapshots are in the laptop's arena, readable on either.
- **Borrowed network**: the phone, whose only link is USB networking to the laptop (it has no Wi-Fi under Torch),
  imports the laptop's `/net` and dials out through it (`import laptop /net /net`, then `dial` works).

## Developing against the host

For development, an unsealed 9P link to the PC hosting the VM is allowed when the kernel's command line says
`devhost=10.0.2.2!5640`: `/lib/startup` then mounts that server at `/n/host` (`import -d`). Until sealed links come (N13), `import` and
`export` are only this: `-u`, unsealed, which `export` refuses without `devhost=`. `export` serves the namespace it's started in as it is
then, each request that may wait in a process of its own. The repository has
`tools/u9srv.py`, a small 9P2000 server that exports a directory of the host's (default: `build/share/`). It works
the same in QEMU (user networking reaches the host at `10.0.2.2`), VirtualBox's NAT, and on a real laptop on the same
LAN (with the host's address), so a program built on the PC can be run on Torch without rebuilding an image
([build.md](build.md)). Nothing unsealed is ever accepted without `devhost` on the command line.

## What Torch doesn't do

No Wi-Fi or Bluetooth (D15). No firewall: nothing listens unless `/lib/startup` starts `listen` for it, and the only
service in the default configuration is the sealed one on port 17019, which refuses every key it hasn't paired. No
NFS, no SMB: other systems are reached over 9P (plan9port's tools, Linux's v9fs) or by copying through `hget` and
`fatfs` on a stick.
