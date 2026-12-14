# rozDroplet protocol, version 1 (LAN)

For writing another rozDroplet client (for example a phone app). Numbers are big-endian unless noted.

## 1. Identity

Each device has one long-term X25519 key pair (the *static* key).

- **id** = the first 16 bytes of SHA-256(static public key).
- **fingerprint** = the first 20 bytes of SHA-256(static public key), read as five big-endian
  32-bit numbers, each `% 10000`, printed as four digits and separated by spaces
  (example: `9165 4352 6960 3422 8163`). Users compare fingerprints once (trust on first use).

## 2. Finding each other (UDP, port 47474)

Every 5 seconds each device sends a broadcast to 255.255.255.255:47474:

| bytes | field |
|---|---|
| 4 | magic `RZDL` |
| 1 | version = 1 |
| 1 | flags: bit 0 = "please answer" (sent at start-up and by a manual scan) |
| 2 | TCP port of the device |
| 16 | id |
| 1 | name length (≤ 48) |
| n | name, UTF-8 |

If bit 0 is set, the receiver answers with its own announcement (flags 0), sent straight to the sender.
Ignore announcements that carry your own id. The name in an announcement is only a hint: the real
identity is the static key learned in the handshake.

## 3. Connection (TCP, the port from the announcement, default 47474)

Every message on the TCP stream is a frame: a **2-byte length** and then that many bytes (≤ 65535).

### Handshake

`Noise_XX_25519_ChaChaPoly_SHA256` (Noise Protocol Framework, revision 34) with the prologue
`rozDroplet/1` (12 ASCII bytes). The side that opens the TCP connection is the initiator.

```
-> e                      payload: empty
<- e, ee, s, es           payload: HELLO (see 4)
-> s, se                  payload: HELLO
```

After the third message both sides call Split(): the first key is initiator → responder.
The remote static key from the handshake identifies the device (its id must match what the user
expects). If both devices connect to each other at the same moment, keep the connection whose
initiator has the smaller static public key (byte-wise compare) and close the other.

### Transport

Each later frame is one Noise transport message (ChaChaPoly, empty associated data, nonce counting
from 0 in each direction). Its plaintext is a message:

| bytes | field |
|---|---|
| 1 | type |
| 8 | message id (random) |
| … | fields: tag (1), length (2), value |

Unknown types and unknown tags must be ignored (newer versions may add them).

## 4. Messages

| type | name | fields | meaning |
|---|---|---|---|
| 1 | HELLO | 1 name, 5 device ("rozOS"), 6 version ("1.0.0") | handshake payload |
| 2 | TEXT | 2 text (UTF-8, ≤ 4000 bytes), 4 time (8 bytes, Unix seconds) | a message |
| 3 | ACK | 3 ref (8 bytes) | the TEXT with this id arrived |
| 4 | PING | – | answer with PONG (same id) |
| 5 | PONG | – | |
| 6 | TYPING | – | the user is typing |
| 7 | BYE | – | closing |

- A TEXT is answered with an ACK every time it arrives (also again, because the earlier ACK can
  be lost); the receiver shows a message id only once.
- The sender keeps a TEXT until its ACK arrives and sends it again on the next connection.
- With nothing to send, a PING goes every 30 s; a connection silent for 90 s is closed.
- Types 16–31 are reserved for files (part 2).

## 5. Limits of version 1

LAN only (no relay yet), no multicast/mDNS, text only. Part 2 adds files; later a relay server
for the internet. A future version will keep this handshake and frame format.
