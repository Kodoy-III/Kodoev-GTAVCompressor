# Kodoev-GTAVOptimizer

a some lightweight, native Win32 C++20 asset optimizer and bloat analyzer blah blah for GTA V (powered by `ragekit`). Built for low-end PCs with zero bloated GUI frameworks, woooow, how great... (apparently it doesn't run on win7 so i don know i have to fix it or something...)

## features (and teetees)
- **Texture Optimizer:** Downscales XXL oversized YTD & embedded YDR textures (`1/2`, `1/4`, `1/8`) with custom minimum resolution thresholds and vector-aware normal map downsampling.
- **[Test] Fast Mip-Chain Trimming:** Instantly drops top mipmap levels without decoding/re-encoding (with fallback to re-encoding or skipping).
- **HI Cleaner:** Strips `+hi.ytd`, `+hidr.ytd`, `+hifr.ytd`, and optional `_hi.ydr` / `_hi.yft` models in a single RPF pass.
- **LOD Reduction:** Replaces High LOD geometry with Medium LOD in `.ydr` drawables.
- **In-Place Safe Rebuild:** Writes `.tmp`, verifies archive/resource integrity, and atomically replaces originals. (don't do that)
- **Bloat Analyzer:** Read-only scanner listing top heaviest RPF, YTD, YDR, YFT, and 4K/2K textures.
- **Native Win32 UI:** Dark/Light/System themes, EN/RU/UK/DE localization (why), Drag & Drop, Skip List exclusions, and live logs.
- also warning biyubiyu red text very scary: this app or program whatever needs to be tested but im lazy it should work fine i guess

## Build (CMake + MSVC or MinGW GCC)
```bash
cmake -B build
cmake --build build --config Release
```





Some benchmark or whatever...
x64w.rpf: 893.92 MiB -> 528.62 MiB | 4,629 textures resized | 150 HI assets removed | 0 errors (and I think after this shi the game will just crash while loading with some default win error text because im tellin ya this program needs to be tested)
