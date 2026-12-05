# Hydrogen host tools import

Imported from `magiclantern_hydrogen` HEAD `d822a3484501a97d8697a095d543dcdca90b5702` on 2026-11-21. Existing 5D4 platform and recorder changes are preserved.

Included: Git module provenance helper; ASCII sanitization of author and subject before embedded-font measurement; standalone raw-stack and af-log host tools; their integration script. The existing shutil.which implementation is retained. Bazel wrappers and private cache/release infrastructure are excluded. Tool documentation carries the 5D4 pixel-format limitations. LICENSE copies come from this repository’s COPYING.

Validation: shell syntax, Git four-field output, archive fallback and ASCII/control-character handling passed. Zig unit and integration tests could not run: Zig is absent, the configured pip index has no ziglang package, and ziglang.org could not resolve from this environment. No claim of successful host-tool build or 5D4 pixel processing is made.

Run with Zig 0.14: `cd tools/raw-stack && zig build test`; likewise for af-log, then `bash scripts/integration-test-zig-tools.sh` from repository root.

## Imported source hashes

| Source path in Hydrogen | SHA256 |
| --- | --- |
| `modules/last_change_info.sh` | `e492a8b37ab9f7a6e669c63524f7c0a62dff153412ac5b39b889b56615b42143` |
| `modules/readme2modulestrings.py` | `a49783a1629f2a638f6e443763985470ceae23047045901468c76077ee089fb6` |
| `scripts/integration-test-zig-tools.sh` | `1c0736b49668abd779c27c460bf7e0b51f9e3adcef33aa2d2f4ee90a08e6c9b9` |
| `tools/raw-stack/README.md` | `f969792c331a7f832020da4aa51899af0787bb1dc03fba3a5d47f57d13b5d740` |
| `tools/raw-stack/USAGE.md` | `169d84168c6665468ed0140bfd6787fb5568e99b4d886d212a099af91626f3fc` |
| `tools/raw-stack/build.zig` | `be637de398be1ec9ab6d1d5436118e3ce3432678ff2fed04f223890ca14d3c1f` |
| `tools/raw-stack/build.zig.zon` | `e0149752a0b0e45fb1279a92565b1a3ad8f4536e2fb5dc363a480f81ff989395` |
| `tools/raw-stack/src/bayer.zig` | `f0058b5c71cc7e783575a707a8de8aaf3e2f67211f94ce16165034b3eaa6d49e` |
| `tools/raw-stack/src/fits.zig` | `08767419faa736667c56899d8c3870191bd61a3f13ee628d46b37e07b9aafdf9` |
| `tools/raw-stack/src/fixture.zig` | `fe74da7743f8d9de31b0c4ab100244fb7fdfa6104688a2e5203c3d7a12c91cb8` |
| `tools/raw-stack/src/main.zig` | `49594ac477b496b747b3a64d4347d3f954f266410ff34e86d61aa89b1c98193b` |
| `tools/raw-stack/src/mlv.zig` | `4049f708944c977b637099e3f90ff2f998f98c676e7da71d3e2e455453c62cb9` |
| `tools/raw-stack/src/pixels.zig` | `44d11e2cc2e14320d2450cb5a9c6152a82b83152a9fd0742f42f7acde2168985` |
| `tools/raw-stack/src/stack.zig` | `853b81c247da6258d63924236d9f296c623eb8244ab68badef80f8909baa1e92` |
| `tools/af-log/README.md` | `85b8c72e969cc10fa886d5c5e04e2a87aa45520fd24877f1ef7205a0c3764a23` |
| `tools/af-log/USAGE.md` | `0e76571faf41f3415290231623119928cf228ce7880a891b7978636c31ea906d` |
| `tools/af-log/build.zig` | `2b9a3e92513a4821aecbe6a83831d27e3609262e5a125c397226c1ac2235f86c` |
| `tools/af-log/build.zig.zon` | `89c8d80bb3b6a2d4ad9f240095ebad7220d554711f74dfa6de1ec68c40ce3950` |
| `tools/af-log/src/detect.zig` | `352710b3958de31c23892684021fc1d3659a190c2392ad4eddd43b3f128b04b0` |
| `tools/af-log/src/main.zig` | `4fd38ddf64d5797525232c0c08a54658313ac30d735a3900646b999340e76062` |
| `tools/af-log/src/mlv.zig` | `750d2c921a0bbd6ee084adf53c09c049bbd042a184de33e64859ad1fce71630b` |
| `tools/af-log/src/timeline.zig` | `2a0fecce883cb427506665c982305c504d2544c7ca69005ca1d1dfd39f64ee31` |
