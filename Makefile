# SPDX-License-Identifier: MIT
# =============================================================================
# mw-splash Makefile —— 使用项目内 gnu-efi 源码构建（无需 EDK2 环境）
# =============================================================================
#
# 常用目标：
#   make                        构建当前架构（默认 x86_64）→ build/x86_64/mw-splash.efi
#   make ARCH=ia32              32 位构建（主机需支持 gcc -m32）
#   make ARCH=aarch64           64 位 ARM 构建（需 aarch64-linux-gnu- 工具链）
#   make logo                   由 assets/mw-logo.png 重新生成 src/SplashLogo.h
#   make clean                  清理构建产物
#   make install DESTDIR=<ESP>  安装为 <ESP>/EFI/BOOT/BOOT<ARCH>.EFI
#
# 依赖：GCC、GNU binutils（ld/objcopy）、make；gnu-efi 源码已随项目置于
# third_party/gnu-efi/，无需系统安装 gnu-efi 包。
# =============================================================================

ARCH ?= x86_64
ifeq ($(ARCH),x64)
  override ARCH := x86_64
endif
ifeq ($(ARCH),aa64)
  override ARCH := aarch64
endif

ifeq ($(filter $(ARCH),x86_64 ia32 aarch64),)
  $(error 不支持的 ARCH='$(ARCH)'（可选：x86_64 / ia32 / aarch64）)
endif

# 工具链（aarch64 需交叉工具链；ia32 在 x86_64 主机上由 GCC 加 -m32）
ifeq ($(ARCH),aarch64)
  CROSS_COMPILE ?= aarch64-linux-gnu-
else
  CROSS_COMPILE ?=
endif
CC      = $(CROSS_COMPILE)gcc
LD      = $(CROSS_COMPILE)ld
OBJCOPY = $(CROSS_COMPILE)objcopy
PYTHON  ?= python3

GNUE_DIR      := third_party/gnu-efi
GNUE_ARCH_DIR := $(GNUE_DIR)/$(ARCH)
BUILD_DIR     := build/$(ARCH)
APP           := mw-splash
APP_SRCS      := \
  src/mw-splash.c \
  src/splash_gfx.c \
  src/splash_input.c \
  src/splash_media.c \
  src/splash_wc.c \
  src/decoders/anim.c \
  src/decoders/bmp_decoder.c \
  src/decoders/gif_decoder.c \
  src/decoders/jpeg_image.c \
  src/decoders/mjpeg_decoder.c \
  src/decoders/mp4_decoder.c \
  src/decoders/png_decoder.c \
  src/decoders/vbg_decoder.c
APP_OBJS      := $(patsubst %.c,$(BUILD_DIR)/%.o,$(APP_SRCS))
APP_SO        := $(BUILD_DIR)/$(APP).so
APP_EFI       := $(BUILD_DIR)/$(APP).efi

# 各架构对应的 UEFI 默认引导文件名
ifeq ($(ARCH),x86_64)
  BOOT_NAME := BOOTX64.EFI
endif
ifeq ($(ARCH),ia32)
  BOOT_NAME := BOOTIA32.EFI
endif
ifeq ($(ARCH),aarch64)
  BOOT_NAME := BOOTAA64.EFI
endif

# 头文件搜索路径（直接使用 vendored gnu-efi 源码树中的头文件）
INCLUDES := \
  -Isrc \
  -I$(GNUE_DIR)/inc \
  -I$(GNUE_DIR)/inc/$(ARCH) \
  -I$(GNUE_DIR)/inc/protocol

# 通用编译选项（与 gnu-efi Make.defaults 保持一致）
COMMON_CFLAGS := \
  -std=c11 -O2 -g \
  -Wall -Wextra -Wstrict-prototypes \
  -ffreestanding -fno-stack-protector -fno-strict-aliasing \
  -fno-merge-all-constants -fshort-wchar -fPIE \
  -DCONFIG_$(ARCH) $(INCLUDES)

ifeq ($(ARCH),x86_64)
  ARCH_CFLAGS  := -DGNU_EFI_USE_MS_ABI -mno-red-zone -maccumulate-outgoing-args \
                  -mno-avx -mno-sse3 -mno-popcnt -mno-bmi2
  ARCH_LDFLAGS :=
  ARCH_GCCFLAGS :=
endif
ifeq ($(ARCH),ia32)
  ARCH_CFLAGS  := -m32 -mno-mmx -mno-sse -mno-avx -mno-sse3 -mno-popcnt -mno-bmi2
  ARCH_LDFLAGS := -m elf_i386
  ARCH_GCCFLAGS := -m32
endif
ifeq ($(ARCH),aarch64)
  ARCH_CFLAGS  :=
  ARCH_LDFLAGS := -z common-page-size=4096 -z max-page-size=4096
  ARCH_GCCFLAGS :=
endif

CFLAGS := $(COMMON_CFLAGS) $(ARCH_CFLAGS) $(EXTRA_CFLAGS)

CRT0     := $(GNUE_ARCH_DIR)/gnuefi/crt0-efi-$(ARCH).o
LDSCRIPT := $(GNUE_DIR)/gnuefi/elf_$(ARCH)_efi.lds
LIBGCC   := $(shell $(CC) $(ARCH_GCCFLAGS) -print-libgcc-file-name)

LDFLAGS := \
  -nostdlib --warn-common --no-undefined --fatal-warnings --build-id=sha1 \
  -z norelro -z nocombreloc -pie -Bsymbolic --no-dynamic-linker \
  $(ARCH_LDFLAGS) \
  -T $(LDSCRIPT) $(CRT0) \
  -L$(GNUE_ARCH_DIR)/lib -L$(GNUE_ARCH_DIR)/gnuefi

LDLIBS := -lefi -lgnuefi $(LIBGCC)

.PHONY: all gnuefi logo clean install

all: $(APP_EFI)

# 由 vendored gnu-efi 构建静态库与 crt0（每次交给其自身 Makefile 做增量判断）
gnuefi:
	@$(MAKE) -C $(GNUE_DIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) lib gnuefi

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: %.c | $(BUILD_DIR)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(APP_SO): $(APP_OBJS) gnuefi
	$(LD) $(LDFLAGS) $(APP_OBJS) -o $@ $(LDLIBS)

$(APP_EFI): $(APP_SO)
	$(OBJCOPY) -j .text -j .sdata -j .data -j .dynamic -j .rodata \
	  -j .rel -j .rela -j .rel.* -j .rela.* -j .rel* -j .rela* \
	  -j .areloc -j .reloc \
	  -O efi-app-$(ARCH) $< $@

logo:
	$(PYTHON) tools/gen_splash_logo.py

install: $(APP_EFI)
	@test -n "$(DESTDIR)" || (echo "usage: make install DESTDIR=<esp-root>" >&2; exit 1)
	install -D -m 644 $(APP_EFI) "$(DESTDIR)/EFI/BOOT/$(BOOT_NAME)"

clean:
	rm -rf build
	rm -rf $(GNUE_DIR)/x86_64 $(GNUE_DIR)/ia32 $(GNUE_DIR)/aarch64
	rm -f $(GNUE_DIR)/lib/ms_va_print.c

-include $(APP_OBJS:.o=.d)
