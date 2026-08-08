# arqft — Reliable UDP File Transfer

A custom reliable file-transfer protocol built on top of raw UDP sockets in C.
Achieves **0% data loss** through selective-ACK retransmission, verified against
simulated packet loss using Linux `tc-netem`.

---

## Motivation

UDP is fast but unreliable — the OS drops packets freely with no recovery.
TCP provides reliability but hides all the mechanisms. This project implements
a minimal, transparent ARQ (Automatic Repeat reQuest) protocol directly on UDP,
demonstrating exactly how reliability can be layered over an unreliable channel.

---

## Architecture

```
┌──────────────────────────────────────────────────────────┐
│                        SENDER                            │
│  Phase 1: Context negotiation (handshake)                │
│  Phase 2: File metadata (name + size)                    │
│  Phase 3: Data transfer with selective retransmit        │
│           ┌──────────────────────────────────────────┐   │
│           │ send window of N packets                 │   │
│           │        ↓                                 │   │
│           │ send ACK_MISSING: "I sent these"         │   │
│           │        ↓                                 │   │
│           │ recv ACK_MISSING: "I still need these"   │   │
│           │        ↓                                 │   │
│           │ retransmit only the missing ones         │   │
│           │ (adaptive window: grows when loss < 25%) │   │
│           └──────────────────────────────────────────┘   │
└──────────────────────────────────────────────────────────┘
                          UDP (unreliable)
┌──────────────────────────────────────────────────────────┐
│                       RECEIVER                           │
│  producer thread  ──recvfrom()──►  thread-safe queue     │
│                                        │                 │
│  consumer thread  ◄────dequeue()───────┘                 │
│       │                                                  │
│       ├─ PKT_CONTEXT  → reply with own context           │
│       ├─ PKT_FILEINFO → allocate tracking array + ACK    │
│       ├─ PKT_DATA     → write chunk to file at offset    │
│       └─ PKT_ACK      → reply with list of missing pkt#s │
└──────────────────────────────────────────────────────────┘
```

---

## Build

```bash
# Requires: gcc, make, iproute2 (for loss tests)
make

# Output: ./sender  ./receiver
```

---

## Usage

**On the receiving machine (start first):**
```bash
./receiver <sender-ip> <output-file> [listen-port] [send-port]
# Example:
./receiver 192.168.1.10 received_file.bin
```

**On the sending machine:**
```bash
./sender <receiver-ip> <file-to-send> [send-port] [listen-port]
# Example:
./sender 192.168.1.20 my_file.bin
```

**Loopback (same machine, two terminals):**
```bash
# Terminal 1
./receiver 127.0.0.1 /tmp/output.bin

# Terminal 2
./sender 127.0.0.1 /path/to/input.bin
```

**Verify 0% data loss:**
```bash
md5sum /path/to/input.bin /tmp/output.bin
# Both hashes must match
```

---

## Port Configuration

| Socket | Default Port | Direction |
|--------|-------------|-----------|
| Sender listens (ACKs)      | 1234 | receiver → sender |
| Receiver listens (data)    | 1235 | sender → receiver |

---

## Testing with Simulated Packet Loss

Uses Linux `tc netem` to introduce artificial UDP packet loss on the loopback interface, then verifies the md5 of the received file matches the original.

```bash
make test
# Runs three scenarios: 0%, 5%, 10% packet loss
```

Manual loss simulation:
```bash
# Add 10% loss
sudo tc qdisc add dev lo root netem loss 10%

# Run transfer and verify
./receiver 127.0.0.1 /tmp/out &
./sender 127.0.0.1 /path/to/file
md5sum /path/to/file /tmp/out

# Remove loss rule
sudo tc qdisc del dev lo root
```

---

## Protocol Design

| Packet Type | Direction | Purpose |
|-------------|-----------|---------|
| `PKT_CONTEXT (1)` | both | Handshake: exchange session IDs |
| `PKT_FILEINFO (2)` | S→R | File name and total size |
| `PKT_DATA (3)` | S→R | One 480-byte chunk of file data |
| `PKT_ACK (4)` | both | ACK/NACK with list of packet indices |

ACK sub-types:
- `ACK_MISSING (1)` — list of packet indices that are missing
- `ACK_ALLRECVD (2)` — all packets confirmed
- `ACK_CLOSE (3)` — end of transfer signal

---

## Project Structure

```
.
├── src/
│   ├── common/
│   │   ├── packet.h       # All shared types and constants
│   │   ├── queue.h        # Thread-safe queue interface
│   │   └── queue.c        # Thread-safe queue implementation
│   ├── sender/
│   │   ├── sender.h       # Sender public API
│   │   └── sender.c       # Sender implementation
│   ├── receiver/
│   │   ├── receiver.h     # Receiver public API
│   │   └── receiver.c     # Receiver implementation
│   ├── main_send.c        # Sender entry point (CLI)
│   └── main_recv.c        # Receiver entry point (CLI)
├── tests/
│   └── test_transfer.sh   # Automated end-to-end test
├── docs/
│   └── INTERNALS.md       # Deep-dive protocol and implementation notes
└── Makefile
```

---

## Known Limitations

- Single file per session (no pipelining of multiple files)
- No encryption or authentication
- File size limited to `INT_MAX` bytes (2 GB on 32-bit `int`)
- Tested on Linux only (uses POSIX sockets and `tc netem`)

---

## License

MIT
