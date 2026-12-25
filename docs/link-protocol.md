# PocketNIC link protocol, version 1

Carries whole IPv4 packets between a board and a phone over BLE. Both sides use the same C code: `firmware/components/pocketnic/src/pnic_link.c`. Fixed byte examples are in `host_test/test_link.c`.

**Status:** tested on the host and on a real ESP32-S3 with a Mac and an iPhone. Not encrypted yet.

## Bearer

| Item | Value |
|---|---|
| Service | `7E570101-2C4B-4B0E-9A53-6F1D0C9E4A10` |
| Board to phone | `7E570102-…`, notifications |
| Phone to board | `7E570103-…`, write without response, at most 244 bytes |
| Smallest usable PDU | 24 bytes (ATT MTU 27) |

The bearer must keep PDUs in order. It may lose them; the link then discards the affected packet.

## PDUs

Byte 0 is `version (2 bits) | type (4 bits) | first (1) | last (1)`. Version is 1. Integers are little endian; addresses are in network order.

| Type | From | After byte 0 | Length |
|---|---|---|---|
| 0 DATA | both | sequence u8, then payload | 3 or more |
| 1 HELLO | phone | session u32, IP MTU u16, window u8, prefix u8, upstream u8, board IP, phone IP, DNS IP, reserved u8 | 23 |
| 2 HELLO_ACK | board | session u32, IP MTU u16, window u8 | 8 |
| 3 CREDIT | both | limit u16 | 3 |
| 4 UPSTREAM | phone | online u8 | 2 |
| 5 CLOSE | both | reason u8: 1 version, 2 protocol error, 3 stopped | 2 |

## Session

1. The phone subscribes, then sends HELLO with a new session number.
2. The board drops everything from an earlier session, answers HELLO_ACK and may send data at once. It may lower the MTU.
3. The phone may send data once it has a HELLO_ACK with its session number. It ignores everything before that.

Either side may end the session with CLOSE. The phone starts every new one, also on the same connection. The board disconnects a phone that opens no session within 10 seconds.

## Data

- One packet is split into fragments; the first and last are flagged. Only DATA uses sequence numbers.
- A missing or repeated fragment discards the packet being assembled. A finished packet must be IPv4 with a length field equal to its real length.
- **Credit:** the window is how many fragments the receiver can queue (at most 64). CREDIT gives the total number of fragments allowed since the session began, modulo 65536. A lost CREDIT is therefore repaired by the next one. Exceeding the limit ends the session.
- Lost packets are not resent. TCP does that.
