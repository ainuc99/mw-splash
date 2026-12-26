# third_party —— 第三方源码

## gnu-efi

- **来源**：<https://github.com/vathpela/gnu-efi>（gnu-efi 官方源码的 GitHub 镜像）
- **版本**：4.0.3（`Makefile` 中 `VERSION`）
- **快照提交**：`fb85278e13f06580885e6509937ef38079ca086e`
  （`loongarch64: support older binutils with local CRT0`）
- **引入方式**：源码快照直接随仓库提供（已移除上游 `.git` 元数据），构建时由项目根
  `Makefile` 在树内编译 `libefi.a` / `libgnuefi.a` / `crt0-efi-*.o`，**不依赖系统
  安装的 gnu-efi 包**，也不需要联网。
- **许可**：见 `gnu-efi/LICENSE`、`gnu-efi/licenses/`（主要为 GPL-2.0-or-later 或
  BSD-3-Clause 双许可；`inc/` 与 `lib/` 为 BSD-3-Clause）。
- **更新方法**：用上游新版本快照替换整个 `gnu-efi/` 目录（删除其 `.git`），并同步
  修改本文件的版本/提交记录；随后执行 `make clean && make` 验证三种架构构建。

> 请勿在本目录内直接修改 gnu-efi 源码；如需补丁请记录在项目根 `README.md` 或单独
> 的 patch 文件中，以便升级时重新评估。
