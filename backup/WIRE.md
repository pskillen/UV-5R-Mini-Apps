# BACKUP wire v1

115200 8N1, no flow control. Exclusive wired receiver. All frames are fixed lowercase ASCII, no spaces, CR or LF. Exactly 32 bytes unless data (544).

    b1TNNNNNNNNCCCCCCCCSSSS[PAYLOAD]KKKKKKKK~

T is one lowercase letter below. N is a fresh nonzero host nonce (8 lower-case hex digits). C is the radio challenge, 8 lower-case hex digits. S is a 4-digit hex sequence. K is CRC32 IEEE as eight lower-case hex digits, zlib.crc32 over all preceding ASCII including b1, T, N, C, S and encoded payload if present. All numbers printed most significant digit first with leading zeros. No brackets on the wire. The payload is 256 raw bytes as 512 lower-case hex digits, two digits per byte in ascending chip order.

1. Open BACKUP. Host sends h (C=00000000 S=0000) once within 60 s. Radio replies w with matching N, nonzero C, S=0000. All further frames use both values unchanged. C comes from the radio clock to detect stale traffic. Neither value authenticates a peer.
2. Host waits silently. Compare CHECK xxxx on the waiting screen to the final four lowercase hex digits of N, retaining leading zeros. Cancel on mismatch. After the waiting screen is visible, leave both PTTs idle 200 ms, hold PTT-B alone for 1 s then release it. Radio sends a with S=0000 after release. 60 s approval window. Press only on the HOLD PTT-B prompt. The app requires 800 ms continuously down and 100 ms continuously released. A gap over 150 ms between approval samples aborts the session. No other input is accepted during approval.
3. Host sends g with S=0000. Radio sends d with the same S and payload. Host verifies and repeats g/d in order, incrementing S exactly once each time through 5fff inclusive. For each pass, 0000..0fff is 1 MiB internal and 1000..2fff is 2 MiB external, both starting at address zero. Pass two adds 3000 to S. Compare every byte of the two passes.
4. Once both passes are complete and identical, the host sends a single f with S=6000. The radio replies z with S=6000 and releases serial. The host must verify z, require a 50 ms quiet interval and check the input queue once more before closing the port. Reject any trailing bytes observed through that final check. Bytes arriving later can escape detection. Verify the interval against USB and cable latency during hardware qualification. The z reply confirms that the app accepted f.

Use one request at a time. Wait at least 5 ms after receiving and validating the complete reply before sending the next request. No retries, pipelining, prefixes, resync or trailing data. Never send an exclamation mark or an uppercase programming command. The host can accept at most one identical local echo of its own request immediately before the matching reply. Reject all other unexpected data.

The app rejects unexpected input delivered to it while the session is active, including leaked echo. It cannot see bytes filtered or dropped by the UART. Open polls up to 32 bytes at a time. A byte after the 32-byte f may reach the core only after the app has sent z and released the link.

There is no error frame. The app times out after 5 s per request after approval, 1 s for a partial request or 90 min overall. The host should stop on any error and use deadlines of 5 s for a response and 65 s for approval. To cancel, stop issuing requests immediately. The first EXIT may only wake the screen or close help. Keep PTT released and press EXIT again if BACKUP remains open. Check for STOPPED or a return to the menu. Reopen for a fresh transfer.

## Limits

The app can only request a serial claim and check how many bytes its table accepted. A revoked claim during a write stops the app. A silent lost claim while waiting expires on the deadline. The underlying UART removes complete local send echoes. A write count does not prove delivery. The receiver must enforce frame length, CRC, session, order, complete coverage and final acknowledgement independently.

The radio sends at most 112 bytes per tick, in five writes per data frame. Its serial ring holds 256 bytes and the system polls up to 32 incoming bytes at a time. A receiver should never send another request before validating the whole reply. This format uses only lowercase letters, decimal digits and a tilde, including for the payload. Echo cannot spell a monitor line or a CHIRP command. Other software sharing the cable can still interrupt the transfer or take the link away.

The app reads the bytes as physically stored. Internal reads have a status. External reads have none. Different initial buffer contents on the two passes help catch a reader that fails to fill the buffer. Identical wrong reads, physical aliasing and changes outside the read intervals can escape comparison. Two matching reads do not establish that a backup will restore successfully.
