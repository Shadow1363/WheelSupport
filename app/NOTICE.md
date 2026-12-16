# Notices

The WheelPad app is GPL-3.0-or-later (`LICENSE`). It is built on Signal Companion
v00.006.000 and the ps5-homebrew-ui kit it carries; `THIRD_PARTY_NOTICES.md` lists them,
every component they bring and everything the build fetches.

## The launch fix (2.3.1)

`tooling/native/sce_module_writer.cpp`, `self_container.cpp` and `ps5-pie.ld` are Signal
Companion's. Its `sce_module_writer.cpp` starts the RELRO mapping at `.data.rel.ro` when that
section exists (the earlier template took it from the GOT, so the mapped segment's file offset
and address disagreed and the console refused to start the app), and rejects any mapped
segment whose file offset and address are incongruent. Those files carry portions derived from
[SharpProspero](https://github.com/SvenGDK/SharpProspero) (Copyright (C) 2026 SvenGDK,
GPL-3.0). The memory fields in `sce_sys/param.json` (`amm`, `attribute`, `attribute3`,
`kernel`) are Signal Companion's.

No proprietary runtime module, encryption key, or game file is included.
