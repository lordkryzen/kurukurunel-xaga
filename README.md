# KuruKurunel for Xiaomi xaga

Linux 6.12.38 for MediaTek MT6895.

## Build

Use Linux, Clang/LLD 23, GNU make, Python 3, flex, bison, bc, Perl, OpenSSL and
libelf development packages, pahole, dtc, and Python pyelftools. Put the LLVM tools on `PATH`.

```sh
JOBS=8 ./build.sh
```

The kernel is built from `arch/arm64/configs/xaga_defconfig`.
The kernel and vendor-compatible module filenames are staged in `out/dist/`.
Output is written to `out/`; set `OUT_DIR` to use another directory.
`./build.sh kernel`, `./build.sh modules`, and `./build.sh dtbs` build each component separately.

This tree uses Aristotle Android 16 VCP firmware and its matching host and codec
drivers. Native xaga VCP support is maintained in the separate legacy repository.

The MT6895 encoder interface has one global QP range rather than separate I/P/B ranges.

Licenses and copyright notices are retained in their respective source trees.

The XGF estimator uses the pinned MiCode LLVM bitcode object included under its
`prebuilt/` directory. The current Clang compiles it before linking the kernel
adapter. Upstream attribution, revision and checksum accompany that input.

> [!CAUTION]
> **This kernel is designed to be used with the unofficial SDK36 vendor image built for Xiaomi Xaga, not the stock vendor.**
>
> The SDK36 vendor is built specifically for Xaga, with its platform components and kernel interfaces designed to work together with this kernel.
>
> Using this kernel with the stock vendor or another vendor image is likely to cause problems, ranging from broken graphics or a blank display to bootloops. Other vendor configurations are not supported.
>
> **TinySys compatibility**
>
> This kernel is designed around the selected TinySys implementation. Using an incompatible TinySys generation or firmware implementation may result in non-functional hardware components or instability. Make sure the selected implementation matches the corresponding vendor and firmware configuration.
>
> **Legacy firmware**
>
> Superseded vendor and firmware implementations will be published separately in a dedicated legacy repository.

## Firmware from Aristotle A16

- `gpueb.img`
- `sspm.img`
- `vcp.img`
- `apusys.img`

## Known bugs

- **None Currently Known**
