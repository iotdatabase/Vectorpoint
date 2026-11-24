# Third-party code

Used only by the C++ asset tools in `tools/` (`tools\build_tools.bat`), not by the game. Each folder keeps its licence.

| Library | Version | Licence | Used for |
| --- | --- | --- | --- |
| [ufbx](https://github.com/ufbx/ufbx) | commit 5955c5c (2026-10-02) | MIT or public domain | FBX reading (binary and ASCII), deflate for .gz files |
| [xatlas](https://github.com/jpcy/xatlas) | commit f700c77 (2022-07-26) | MIT | UV unwrapping and atlas packing |
| [meshoptimizer](https://github.com/zeux/meshoptimizer) | commit f0a684f (2026-10-14) | MIT | Mesh simplification, vertex welding |
| [stb_vorbis](https://github.com/nothings/stb) | v1.25 (stb_vorbis.c, master on 2026-11-21) | public domain or MIT | Ogg Vorbis decoding (tools/sndbuild.cpp) |

The files are copied unchanged from those commits.
