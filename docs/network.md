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
| Local ports | Those the kernel chooses are random in 49152 to 65535, but none of the last 512 it gave out: the other end may hold the old connection in TIME-WAIT, and resets a SYN whose number is still in its window |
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
Root certificates are a file, `/lib/tls/roots`, updated by copying a newer one: Mozilla's, as curl publishes them
(`third_party/cacert`, D10). TLS 1.3 waits for BearSSL or another
small library to provide it. There's no TLS server in the first versions.

As built (`lib/libsec/tls.c`, sec(2)): `tlsclient(fd, host, roots)` reads the roots (PEM; anything else in the file is
passed over), does the handshake on `fd` and returns the plaintext end of a pipe, as `sealdial` does. Two processes carry
it after the handshake, each with its own copy of BearSSL's engine and using one direction of it: in TLS 1.2 the two
directions share nothing once the keys are made. What the receiving copy would send (the answer to a `close_notify`,
the refusal of a renegotiation) is dropped, since only the sending copy's record count is right; renegotiation is
refused. Offered: ECDHE with ECDSA or RSA, and ChaCha20-Poly1305 or AES-GCM; nothing without forward secrecy, no CBC.
The certificate's dates are checked against `time()`, so a machine whose clock is far wrong refuses every server;
BearSSL's randomness is 32 bytes of `/dev/random`. The `tlsclient` program is `dial` over TLS.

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
   passphrase set, it's stored in the clear and the machine is only as safe as its disk. As built: Argon2id with
   64 MB and three passes (RFC 9106's second recommended choice, in one lane: Monocypher runs lanes one after another
   anyway), a random 16-byte salt, and XChaCha20-Poly1305 with a random nonce sealing the key; the line keeps the
   parameters, so they can grow. The derivation runs in a child of Tinderbox, whose 64 MB go when it ends.
   `tinderbox -p` sets or changes the passphrase (none: the clear again); a sealed key's passphrase is asked for on
   the console as Tinderbox starts, and with none given it ends and the machine has no sealed links.
2. `pair` on both machines: one with no address waits for the other's call, on TCP port 17020 (`pair` in `ndb`); the
   other is given its address. (Finding each other on the same LAN by a UDP broadcast on port 17019 is to come.)
   They run a Noise `XX` handshake: each learns the other's public key and name (the second and third messages'
   payloads, sealed), and both derive the same handshake hash.
3. Both screens show six digits taken from the handshake hash (its first four bytes, high first, modulo a million).
   If they match, the owner types `yes` on both. A machine in the middle would have made two different handshakes,
   and the digits would differ. Each end sends the other its owner's answer sealed under the handshake's keys, and
   pairs only if both said yes.
4. Each saves the other's name and public key in `/adm/keys/peers`, and the export profile to give it
   (`default`, for `/lib/export/default`, unless told otherwise).

`pair -l` lists peers; `pair -d phone` forgets one, and its next call is refused. `pair -n name` keeps the other
machine under that name rather than its own (every machine is `torch` until its owner names it).

### Tinderbox

`tinderbox` is the key agent (Plan 9's factotum, smaller): a file server, posted as `/srv/tinderbox` and mounted at
`/n/keys`, that holds this machine's private key and its peers' public keys, and does the handshakes that need the
private key, which never leaves it. A program that pairs or seals passes the handshake's messages between the other
end and Tinderbox, and gets from it only what the handshake made: the other end's name and key, the session's keys
and the handshake's hash.

| File | |
|-|-|
| `key` | This machine's name and public key: `torch 64-hex-digits` |
| `peers` | A line per paired machine: `name key profile` |
| `ctl` | `add name key [profile]`, `del name`: the peers kept in `/adm/keys/peers` as they change |
| `rpc` | A handshake, one for each open |

Written to `rpc`, `call xx` (pairing) or `call kk name` (a sealed call to a peer) starts this end's side of a
handshake as the initiator, `answer xx` or `answer kk` as the responder. Each read then says what's next: `send hex`,
a message to send the other end, or `recv`, which wants the other end's next message written back as `recv hex`;
and at the end `done name key hash sendkey recvkey`, all hex but the name. Answering `kk`, Tinderbox doesn't know
who calls until the first message, so it tries each peer's key on it: the one it opens is the caller, and with none
the write fails, `not a paired machine`. The caller's identity never crosses the network in the clear. Any error
ends the conversation; the next write must start another.

Its store is a directory, `/adm/keys` (`-k dir` for another): `machine`, the key pair, and `peers`, as the file of
that name. With no `machine` there, Tinderbox makes a key pair from `/dev/random` and writes it; if it can't be
written (a read-only root), the key lives as long as Tinderbox does, and it says so.

### Sealed links

Every call between paired machines, to TCP port 17019 (`torch` in `ndb`), is **sealed**:

1. A Noise `KK` handshake (both static keys already known): mutual authentication and fresh session keys in one round
   trip. An unknown key is refused before any 9P is read.
2. Then records: a 2-byte length, ChaCha20-Poly1305 ciphertext and tag, with a counter nonce per direction. Records
   carry the 9P messages; a record that fails authentication ends the connection.
3. The first record names the service (`export`, `carry cmd`, `ash`); the answering end says `ok`, or why
   not, in the second; then 9P or the service's own protocol. (`import`'s remote path is its attach's name, as
   unsealed.)

This is done in user mode, by libsec (`sealdial`, `sealrelay`): `import` and `carry` make the call, and two
processes move records between it and a pipe, whose plaintext end `import` mounts. On the answering side, `listen`
(started by `/lib/startup` where the root is on a disk, so there's somewhere to keep keys) runs `seal -s`, which runs
the service on the plaintext end of a pipe of its own, with `$peer` and `$profile` set: `export -s -n
/lib/export/PROFILE`, `carry -s cmd`, or `ash store` ([storage.md](storage.md), "Snapshots on another machine").
A call is refused before anything is read if Tinderbox doesn't know the caller's key; the caller's Tinderbox refuses
to call a machine it doesn't know. The cost is a pipe hop and a copy per message; if that shows up in `#k/prof`,
sealing moves into the kernel as a protocol device, as Plan 9's TLS device did.

`carry` serves this namespace on the call, as `export -s`; the other end mounts it at `/mnt/term`, binds its
`dev/cons`, `consctl`, `kbd` and `mouse` over its own, and runs the command with rc, in a note group of its own.
Before it serves, `carry` binds a new pipe (`#|`) at `/mnt/carry`, so the far end finds its other end at
`/mnt/term/mnt/carry/data`: Plan 9's `cpu` serves a small file system of notes for the same purpose. Lines go both
ways on it. An interrupt typed here is caught by `carry`, which writes `interrupt`, and the far end posts that note
to the command's group; when the command ends, the far end writes `status` and its wait message, and `carry` exits
with that. A link that ends with no `status` line makes carry's status `link ended`. `export` ignores the note
`interrupt`: the console sends ^C to the group of whoever opened `/dev/cons` last, which under `carry` is the
`export` serving the far end, and a server mustn't die of what's meant for the program it serves (a read it is
waiting in still returns `interrupted`, as it would locally). Lantern's window isn't carried yet.

### What a peer sees

`/lib/export/NAME` is a namespace file, the same language as `/lib/namespace`, built in a clean namespace for each
call from that peer. A clean namespace's `/` is the boot image's, which has nothing private in it: a peer sees that
and what its profile binds, never the root disk's `/adm`, where the keys are. The default, as built:

```
# /lib/export/default: what a paired machine may use.
bind '#c' /dev
bind -a '#m' /dev
bind -a '#v' /dev
bind -a '#A' /dev
bind -a '#P' /dev
bind '#p' /proc
# on a machine whose root is on a disk, its homes too:
# bind -c '#H/main/home' /home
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
`devhost=10.0.2.2!5640`: `/lib/startup` then mounts that server at `/n/host` (`import -d`). `import -u` and `export -u` are this:
unsealed, which `export` refuses without `devhost=`. `export` serves the namespace it's started in as it is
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
