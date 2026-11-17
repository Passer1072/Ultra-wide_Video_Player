# Lua 5.4.9 (vendored)

Source: https://www.lua.org/ftp/lua-5.4.9.tar.gz  
SHA-256: `2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6` (as published on lua.org)  
License: MIT, see `LICENSE` (copied from the notice at the end of `lua.h`).

This is the unmodified `src/` directory of the release **without** these files:

| Left out | Why |
|---|---|
| `lua.c`, `luac.c` | stand-alone interpreter / compiler |
| `liolib.c`, `loslib.c`, `loadlib.c`, `ldblib.c` | the `io`, `os`, `package` and `debug` libraries: interactive scripts in a `.uwv` are sandboxed and must not reach files, processes or native code, so those libraries are not even compiled in |
| `linit.c` | opens all standard libraries; `src/interact/` opens the allowed ones itself |

To update: download the new release, verify its checksum, replace the files here (keeping the list above).
