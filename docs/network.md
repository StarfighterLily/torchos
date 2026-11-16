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
| `#I` | Kernel | ARP, IPv4, ICMP, UDP, TCP; interfaces, routes, connections as files. IPv6 later |
| `cs`, `dns` | User mode | Names to addresses: the connection server and the DNS resolver, both file servers |
| `ipconfig` | User mode | DHCP, or static configuration, writing `/net/ipifc` |
| `listen` | User mode | Accepts calls on announced ports and runs a program for each |
| `tinderbox`, `seal` | User mode | Keys, pairing, and encrypted 9P between your machines |
| `hget`, `ping`, `con`, `netstat`, `timesync`, `import`, `export`, `carry`... | User mode | The programs |

## `/net`

### Interfaces

`#l` gives each network card a directory. A connection to it filters frames by EtherType:

```
% ls /net/ether0
addr  clone  ifstats  stats
% cat /net/ether0/addr
525400123456
```

`#I` configures IP on top. An interface is made by `clone` and set up through its `ctl`, which reads back as the
commands that set it up (principle 4):

```
% cat /net/ipifc/0/ctl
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

Each protocol is a directory of connections. To call out (Plan 9's protocol exactly):

1. Open `/net/tcp/clone`. Reading it gives the connection's number, N; the open file is `/net/tcp/N/ctl`.
2. Write `connect 93.184.215.14!80` to it.
3. Open `/net/tcp/N/data` and read and write the stream.

To take calls: write `announce *!564` to a new connection's `ctl`, then open `/net/tcp/N/listen`, which blocks
until a call comes and returns the `ctl` of a new connection for it. Each connection's `local`, `remote` and `status`
files say where it goes and what state it's in. The library's `dial`, `announce`, `listen` and `accept` do these
steps.

UDP connections are the same, with `headers` written to the `ctl` for a server that wants each datagram's source.
`/net/icmp` does pings.

### Names: `cs` and `dns`

`dial("tcp!example.com!https")` writes the dial string to `/net/cs`, the **connection server**, which reads back
`/net/tcp/clone 93.184.215.14!443` (one line per address to try). `cs` knows service names from `/lib/ndb/common`
(`http 80`, `https 443`, `9fs 564`, `torch 17019`...), machines from `/lib/ndb/local` and the network's DHCP answer,
and asks `dns` for the rest. `dns` is a caching resolver mounted at `/net/dns`: write `example.com ip`, read the
answers. Both are file servers started by `/lib/startup`.

`/lib/ndb/local` holds what the owner wants named:

```
sys=laptop  ip=192.168.1.40
sys=phone   ether=a4c1389e0011
```

## Configuring

`ipconfig` (run by `/lib/startup` for each Ethernet interface with a cable) does DHCP: discovers, requests, writes the
address, route and DNS servers, and renews in the background. `ipconfig -s 192.168.1.40/24 192.168.1.1` sets a
static address. Since the interface and route files read back as commands, a working configuration can be saved
(`cat /net/ipifc/0/ctl /net/iproute > /adm/net`) and replayed.

`timesync` sets the clock by SNTP once the network is up, writing `/dev/time`; machines without a battery-backed clock
(phones under Torch, sometimes) depend on it.

## The IP stack

`#I` is written for Torch (D9, open) in `kernel/port/ip/`:

| | |
|-|-|
| ARP | A cache per interface, with retries and timeouts; gratuitous ARP on address change |
| IPv4 | Forwarding off by default; fragment reassembly (a timeout and a memory cap); checksums in software, or offloaded where the driver offers |
| ICMP | Echo, unreachable, time exceeded; answers are rate limited |
| UDP | Ports, checksums, `headers` mode |
| TCP | RFC 9293: the state machine, retransmission with RTT estimation (RFC 6298), slow start and congestion avoidance (NewReno), fast retransmit and recovery, window scaling, timestamps, SACK later; keepalives off unless asked. Connections' memory (send and receive buffers, 64 KB each by default, growing to 1 MB) counts against the process's commit |
| Loopback | `/net/ipifc` has a loopback interface for 127.0.0.1 |
| IPv6 | Later: the files and dial strings already allow it, as Plan 9's did |

Testing: QEMU's user networking and VirtualBox's NAT are the first peers; then a Linux host on a bridged or host-only
network, with `iperf3`-style transfers (a Torch `tcptest`), packet captures (`snoopy` on Torch, Wireshark on the host)
and fault injection in `#l` (`ctl` takes `drop 1%`, `reorder 1%`, `dup 1%`, for tests only).

If writing TCP stalls the roadmap, the fallback (D9) is lwIP's TCP behind the same `/net` files.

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
`devhost=10.0.2.2!5640`: `/lib/startup` then mounts that server at `/n/host` with `import -u`. The repository has
`tools/u9srv.py`, a small 9P2000 server that exports a directory of the host's (default: `build/share/`). It works
the same in QEMU (user networking reaches the host at `10.0.2.2`), VirtualBox's NAT, and on a real laptop on the same
LAN (with the host's address), so a program built on the PC can be run on Torch without rebuilding an image
([build.md](build.md)). Nothing unsealed is ever accepted without `devhost` on the command line.

## What Torch doesn't do

No Wi-Fi or Bluetooth (D15). No firewall: nothing listens unless `/lib/startup` starts `listen` for it, and the only
service in the default configuration is the sealed one on port 17019, which refuses every key it hasn't paired. No
NFS, no SMB: other systems are reached over 9P (plan9port's tools, Linux's v9fs) or by copying through `hget` and
`fatfs` on a stick.
