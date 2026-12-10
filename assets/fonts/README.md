# Fonts

The whole UI and every watch face are drawn from these TrueType files. They are built into
the firmware (`components/watch_core/CMakeLists.txt`) and read from here by the PC preview
(`tools/face_preview`). All files are unmodified copies.

| File | Family name in face files and `theme.c` | Font | Licence |
|---|---|---|---|
| `Jost-700-Bold.ttf` | `display` | Jost Bold, by indestructible type* | SIL Open Font License 1.1, `OFL-Jost.txt` |
| `Jost-600-Semi.ttf` | `label` | Jost Semibold | SIL Open Font License 1.1, `OFL-Jost.txt` |
| `IBMPlexMono-Medium.ttf` | `mono` | IBM Plex Mono Medium | SIL Open Font License 1.1, `OFL-IBMPlexMono.txt` (Reserved Font Name "Plex": fine for unmodified copies like this one, so **don't subset or edit it**) |

These are the PlonkWorks design system's faces: Jost for words, IBM Plex Mono for values.

**Sources:**
- Jost: `github.com/indestructible-type/Jost`, `fonts/ttf/`, at commit
  `35f141c970538f1ed0f235789c19156b3ce2a762`, fetched 2026-12-09.
- IBM Plex Mono: `github.com/google/fonts`, `ofl/ibmplexmono/`, at commit
  `5026800714d07231937d92eb4cceabf06e05d74e`, fetched 2026-12-09 (byte-identical to PlonkFlash's copy).

**sha256:**
```
45136d63fdbe5d304d2c23487918fe6bb84d0de40e0c3bc18e2fe75f8a8d1686  Jost-600-Semi.ttf
95f16d07698549232a121443d9fdef129de15b209d70c8804f28df49bf594838  Jost-700-Bold.ttf
a9b4c49bb299e05b5f6c481e7fb5e78943d2793249a0c8874ab574a2d1ea6755  IBMPlexMono-Medium.ttf
```
