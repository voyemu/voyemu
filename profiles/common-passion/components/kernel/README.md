# Passion Android 11 development kernel

The `qinggan-11` development kernel (`profiles/common-qinggan-11/components/kernel`) with 802.1Q VLAN support for the Passion profile. `component.json` is a variant recipe: it names the base recipe, whose source, compiler, patches, driver and stock configuration it builds unchanged, and adds its own patches and Kconfig values after them.

## Why VLAN

In the car the Android vendor init service `mega_vlan_config` runs `/vendor/bin/config_vlan.sh`, which creates `eth0.3`, `eth0.4`, `eth0.6`, `eth0.7` and `eth0.10` to `eth0.14` with `vconfig` and their egress priority maps; `/vendor/bin/someipd.sh` waits for `eth0.10` to `eth0.14` and starts one `someipd` per VLAN, and EthernetService gives each VLAN its static `.40` address from the product overlay. The stock API 30 kernel has `# CONFIG_VLAN_8021Q is not set`, so these OEM scripts cannot run unchanged.

## Configuration and ABI

`CONFIG_VLAN_8021Q=y` is the only enabled Kconfig option over the base; GVRP, MVRP and bridge VLAN filtering, which it makes visible, stay off. On its own the option would add `vlan_info` in the middle of `struct net_device` and change the layout and CRC of every symbol that uses it, so the stock vendor modules would no longer load. `vlan-kabi.patch` moves `vlan_info` into the reserved slot `ANDROID_KABI_USE(1, ...)` at the end of `struct net_device`: the layout stays that of the stock kernel, genksyms sees the reserved field, and the module ABI guard of the base recipe checks all imported CRCs of each ABI as before.

## Build

From the repository root, use a fresh absolute `WORKSPACE` on a case-sensitive volume. Neither path may contain spaces. Set `STOCK_API30_BASE` to the extracted SDK directory containing `kernel-ranchu` and `ramdisk.img` for the desired guest ABI.

```bash
set -eu
: "${WORKSPACE:?}" "${STOCK_API30_BASE:?}"
recipe=profiles/common-passion/components/kernel
src/prepare/kernel/kernel-tool.sh "$recipe" prepare "$PWD" "$WORKSPACE" "$STOCK_API30_BASE"
src/prepare/kernel/kernel-tool.sh "$recipe" build "$PWD" "$WORKSPACE" 2
src/prepare/kernel/kernel-tool.sh "$recipe" publish "$PWD" "$WORKSPACE"
```

Requirements and stages are those of the [base recipe](../../../common-qinggan-11/components/kernel/README.md#build). `publish` accepts only the configuration changes of the base plus the variant values and records the variant deviation in the descriptor.

Local `publish` writes `Image` and `build.json` under `.local/profiles/common/development-kernel/<sha256>/` and `development-kernel.json` in the workspace. It does not publish a release or change pins.

The `kernels` workflow compares two Linux builds byte for byte. The `assets` workflow publishes `Image` in `kernel-passion-<key8>` for arm64-v8a or `kernel-passion-x86_64-<key8>` for x86_64. `key8` comes from the build inputs, not the image digest. Machine preparation uses the pinned image; no local kernel build is required. See [CI](../../../../docs/dev/ci.md#the-kernels-workflow).
