# rts_mz / PikaPython `flash()` NameError — root cause

## Symptom
```
>>> flash('/sdcard/firmware/PY32F040xx_64.FLM','/sdcard/firmware/FSmartGlassFilm.hex')
NameError: name ''/sdcard/firmware/PY32F040xx_64.FLM'' is not defined
 -> REF '/sdcard/firmware/PY32F040xx_64.FLM'            (#1)
```

## Root cause (confirmed)
The VM disassembly is the tell: a normal call compiles to `STR /a`, `STR /b`,
`RUN flash`, but here the first instruction of line 1 is `REF '/a'`. That only
happens when the token starting at the quote is not classified as a string
literal, i.e. when a non-printable byte sits directly in front of it:

- `Lexer_getTokenStream()` only enters string mode when the quote is not
  preceded by `\`; every other leading byte stays part of the token.
- `Lexer_setSymbel()` decides literal vs symbol from `buff[0]`. A control byte
  such as `0x0E` makes the token a symbol, so the argument becomes a
  reference, `AST_parseStmt()` emits `REF <token>` and the const keeps the
  quotes. The terminal shows nothing for that byte, so the line *looks* right.

Reproduced on the PC with the unmodified kernel (same `pika_config.h`):
`flash(\x0e'/a','/b')` produces exactly the pasted output, and so do `0x19`,
`0x1A`, `0xFF`, ...

## Decision: no filtering in the firmware
`pikaPythonShell()` stays untouched and the platform layer passes the CDC bytes
through as they arrive (plain `cdc_console_read()`), i.e. exactly what Pika
expects. Upstream only special-cases NUL, BS, TAB, ESC and CR/LF and leaves
every other byte in the line buffer, so a control byte that reaches the console
still produces the `REF` error above: the root cause is on the transport side,
not in the script or the flasher.

A `pika_platform_repl_recv()` filter (drop bytes no keyboard can produce,
report them) was implemented and verified, then removed on request.

## Verification
- PC, unmodified kernel + the same `pika_config.h`: the exact command parses to
  `STR /a`, `STR /b`, `RUN flash`; `flash(\x0e'/a','/b')` reproduces the pasted
  error verbatim.
- Host harness (the real `pika_shell_support.c` + stub ESP-IDF/FreeRTOS headers
  + a scripted CDC port) drives the stock shell: a clean line runs `flash()`
  with both arguments, so the console path itself is sound.

## If it happens again
1. The tell is `REF '/path'` as the *first* instruction of the line.
2. Compare with `flminfo('/sdcard/...FLM')` (single argument): if that fails
   too, the stray byte is at the start of the line; if only the two-argument
   form fails, look at the comma/second-argument boundary.
3. Look at the host side (terminal/tool) and the CDC receive path
   (`usb_cherryusb.cpp`: `cdc_out_callback` → StreamBuffer → `cdc_console_read`).

## Useful files
- main/pikapython/pika_shell_support.c — console, REPL, platform hooks
- main/pikapython/pika_flasher_support.cpp — flash()/flminfo() bindings
- components/rts_link/port/esp32/usb_cherryusb.cpp — CDC-ACM endpoints
- components/python/pikapython/pikascript-core/PikaParser.c — lexer/AST
- components/python/pika_config.h — PIKA_LINE_BUFF_SIZE=512, SETJMP=1
