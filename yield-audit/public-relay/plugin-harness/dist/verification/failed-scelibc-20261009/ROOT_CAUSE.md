# VYRP00001 first hardware crash

The first hardware launch crashed before report publication.

- PSP2 core SHA-256: `0357352b3c9ef1740c61ec632113b8c477657b9eca9a9e67e63ddca675b5ee4e`.
- Crashed thread: `VYRP coordinator`.
- Exception: page-translation prefetch abort at PC `0x00000000`.
- Runtime LR: `0x81021401`, corresponding to the return after the harness call to
  the weak import `vyrPluginSourceIdentity()` at linked address `0x810013fc`.
- TTY immediately before coredump: `Library not found: [SceLibc, ver=1]`.
- The deployed SUPRX input contained strong `SceLibc` imports for `calloc`,
  `free`, and `memset`.
- The SUPRX module image was present but its export library was not registered;
  the harness weak import therefore remained null and branched to address zero.

The proprietary core itself remains in `.reverse-tmp` and is intentionally not
copied into the frozen public artifact bundle. Parsed evidence and hashes are
preserved here.
