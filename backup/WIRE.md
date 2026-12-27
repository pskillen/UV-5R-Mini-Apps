# BACKUP wire v1

115200 8N1, no flow control. Exclusive wired receiver. All frames are fixed lowercase ASCII, no spaces, CR or LF. Exactly 32 bytes unless data (544).

    b1TNNNNNNNNCCCCCCCCSSSS[PAYLOAD]KKKKKKKK~

T is one lowercase letter below. N is a fresh nonzero host nonce (8 lower-case hex digits). C is the radio challenge, 8 lower-case hex digits. S is a 4-digit hex sequence. K is CRC32 IEEE as eight lower-case hex digits, zlib.crc32 over all preceding ASCII including b1, T, N, C, S and encoded payload if present. All numbers printed most significant digit first with leading zeros. No brackets on the wire. The payload is 256 raw bytes as 512 lower-case hex digits, two digits per byte in ascending chip order.

1. Open BACKUP. Host sends h (C=00000000 S=0000) once within 60 s. Radio replies w with matching N, nonzero C, S=0000. All further frames use both values unchanged. C comes from the radio clock to detect stale traffic. Neither value authenticates a peer.
2. Host waits silently. Compare CHECK xxxx on the waiting screen to the final four lowercase hex digits of N, retaining leading zeros. Cancel on mismatch. After the waiting screen is visible, leave both PTTs idle 200 ms, hold PTT-B alone for 1 s then release it. Radio sends a with S=0000 after release. 60 s approval window. Press only on the HOLD PTT-B prompt. The app requires 800 ms continuously down and 100 ms continuously released. A gap over 150 ms between approval samples aborts the session. No other input is accepted during approval.
3. Host sends g with S=0000. Radio sends d with the same S and payload. Host verifies and repeats g/d in order, incrementing S exactly once each time through 5fff inclusive. For each pass, 0000..0fff is 1 MiB internal and 1000..2fff is 2 MiB external, both starting at address zero. Pass two adds 3000 to S. Compare every byte of the two passes.
4. If both passes complete and identical host sends f with S=6000. Radio sends z with S=6000 and releases serial. Require z for success.

No retries, pipelining, prefixes, resync or trailing data. Host can accept at most one identical local echo of its own request immediately before its matching reply. Reject all other unexpected data. Host waits at least 5 ms after receipt before sending next frame. App fails closed on any unexpected bytes including leaked echo. No error frame. EXIT, silence (5 s per request after approval, 1 s max for partial requests), any failure, or session total of 90 min terminates. Host should stop on any error and use deadlines of 5 s for a response, 65 s for approval. Reopen for a fresh transfer. To cancel, stop issuing requests. No '!' or uppercase programming commands, even in an echo.

## Limits

The app can only request a serial claim and check how many bytes its table accepted. A revoked claim during a write stops the app. A silent lost claim while waiting expires on the deadline. The underlying UART removes complete local send echoes. A write count does not prove delivery. The receiver must enforce frame length, CRC, session, order, complete coverage and final acknowledgement independently.

The radio sends at most 112 bytes per tick, in five writes per data frame. Its serial ring holds 256 bytes and the system polls up to 32 incoming bytes at a time. A receiver should never send another request before validating the whole reply. This format uses only lowercase letters, decimal digits and a tilde, including for the payload. Echo cannot spell a monitor line or a CHIRP command. Other software sharing the cable can still interrupt the transfer or take the link away.

The app reads the bytes as physically stored. Internal reads have a status. External reads have none. Different initial buffer contents on the two passes help catch a reader that fails to fill the buffer. Identical wrong reads, physical aliasing and changes outside the read intervals can escape comparison. Two matching reads do not establish that a backup will restore successfully.
