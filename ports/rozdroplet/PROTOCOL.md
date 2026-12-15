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
| 1 | HELLO | 1 name, 5 device ("rozOS"), 6 version ("1.2.0"), 7 avatar hash (8 bytes, 1.2) | handshake payload |
| 2 | TEXT | 2 text (UTF-8, ≤ 4000 bytes), 4 time (8 bytes, Unix seconds) | a message |
| 3 | ACK | 3 ref (8 bytes) | the TEXT with this id arrived |
| 4 | PING | – | answer with PONG (same id) |
| 5 | PONG | – | |
| 6 | TYPING | – | the user is typing |
| 7 | BYE | – | closing |
| 8 | AVREQ | – | (1.2) "send me your picture" |
| 9 | AVATAR | 15 data (PNG ≤ 60000 bytes; missing = picture removed) | (1.2) my profile picture |

- A TEXT is answered with an ACK every time it arrives (also again, because the earlier ACK can
  be lost); the receiver shows a message id only once.
- The sender keeps a TEXT until its ACK arrives and sends it again on the next connection.
- With nothing to send, a PING goes every 30 s; a connection silent for 90 s is closed.
- Types 16–31 are for files (section 5); 24–31 stay reserved.
- Pictures (1.2): HELLO carries the first 8 bytes of SHA-256 of the sender's PNG (tag 7), or no
  tag 7 if it has none. A receiver whose stored copy differs sends AVREQ and gets AVATAR; without
  tag 7 it deletes its copy. A changed picture is also pushed (AVATAR) to connected devices.

## 5. Files (rozDroplet 1.1)

A transfer has an 8-byte id (the message id of its FOFFER), chosen by the sender. The rozOS
sender uses the first 8 bytes of SHA-256(own public key | name | size | mtime), so offering the
same unchanged file again gives the same id and the receiver can resume it.

| type | name | fields | meaning |
|---|---|---|---|
| 16 | FOFFER | id = transfer id; 10 name (UTF-8, no path), 11 size (8 bytes BE) | "may I send this?" |
| 17 | FACCEPT | 3 ref; 14 offset (8 bytes BE) | yes - start at this offset (bytes already here) |
| 18 | FREJECT | 3 ref | no |
| 19 | FCHUNK | id = transfer id; 14 offset; 15 data (≤ 49152 bytes) | a piece of the file |
| 20 | FPROGRESS | 3 ref; 14 offset | everything before this offset arrived |
| 21 | FDONE | id = transfer id; 12 sha256 (32 bytes, whole file) | all chunks sent |
| 22 | FRESULT | 3 ref; 16 ok (1 byte: 1 = hash matches) | the receiver's verdict |
| 23 | FCANCEL | 3 ref | stop (either side) |

- The sender keeps at most 256 KiB sent but not yet confirmed by FPROGRESS; the receiver sends
  FPROGRESS about every 64 KiB and at the end.
- The receiver writes only a chunk whose offset equals what it already has; others are ignored.
- On FACCEPT with offset N the sender hashes the first N bytes of its file again, so the final
  SHA-256 always covers the whole file. If the hashes differ the receiver deletes the file and
  answers FRESULT ok = 0; the user sends again.
- If the connection breaks, the sender goes back to "offered" and sends FOFFER again on the next
  connection (and every 15 s while connected, in case one is lost). A receiver that already
  accepted answers at once with FACCEPT from its current size - this is resume.
- 1.2: on a new connection the receiver also sends FACCEPT for its running transfers; a sender
  that no longer knows the transfer answers FCANCEL. A second FACCEPT for a running transfer is
  ignored. An offer for a transfer that was declined, cancelled or failed asks the user again.
- Names from the other side are cleaned: no `/`, `\`, control characters or leading `.`.

## 6. Limits

LAN only (no relay yet), no multicast/mDNS. Later a relay server for the internet. A future version will keep this handshake and frame format.
