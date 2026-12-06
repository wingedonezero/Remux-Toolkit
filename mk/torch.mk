# torch (the C++ library, ROCm build): the one dependency that is neither in
# libs/ nor built by us. It is PyTorch's own prebuilt C++ package ("libtorch"),
# pinned to one version and unpacked once into a shared folder outside the
# repo, so every worktree and both build modes use the same copy (the download
# is 6 GB). We build against it: its headers are included by src/gpu only, and
# rtk-gpu loads its libraries from there.
#
#   TORCH_DIR   where the build finds it: $(TORCH_ROOT)/$(TORCH_VERSION),
#               holding include/ and lib/. local.mk may point it elsewhere.
#   make torch  downloads and unpacks the pinned version into that place.
#               TORCH_ROOT must exist and be writable first:
#                   sudo mkdir -p /opt/libtorch && sudo chown "$USER": /opt/libtorch
#
# Version: 2.14.1, the one Video-Sync-GUI pins (2026-11-13): the same
# unpacked copy serves both apps.
#
# PyTorch publishes no checksum for these zips: the sha256 pins the download
# to the file that was checked on 2026-11-13, it does not prove its origin.
# A new version unpacks next to the old one.

TORCH_VERSION := 2.14.1+rocm7.2
TORCH_ROOT    ?= /opt/libtorch
# Where `make torch` puts it: always the pinned place, whatever TORCH_DIR says
# (a local.mk override must not make the download think it is already done).
TORCH_HOME    := $(TORCH_ROOT)/$(TORCH_VERSION)
TORCH_DIR     ?= $(TORCH_HOME)
TORCH_URL     := https://download.pytorch.org/libtorch/rocm7.2/libtorch-shared-with-deps-2.14.1%2Brocm7.2.zip
TORCH_SHA256  := cde5cde36fd08548d143096c07385a3a5961de46d795aaeeb9a9d9d56a78a944
TORCH_FILE    := $(TORCH_ROOT)/download/libtorch-$(TORCH_VERSION).zip

TORCH_FOUND := $(wildcard $(TORCH_DIR)/lib/libtorch.so)

# A file already in download/ with the pinned checksum is used as it is; one
# that is incomplete is continued. After unpacking, the main libraries are
# test-loaded, so a package this system cannot load is caught here and not at
# the first run of rtk-gpu.
.PHONY: torch
torch:
	@if [ -e "$(TORCH_HOME)/lib/libtorch.so" ]; then \
	    echo "torch $(TORCH_VERSION) is already at $(TORCH_HOME)"; exit 0; fi; \
	if [ ! -d "$(TORCH_ROOT)" ] || [ ! -w "$(TORCH_ROOT)" ]; then \
	    echo "$(TORCH_ROOT) does not exist or is not writable. Create it once:"; \
	    echo "    sudo mkdir -p $(TORCH_ROOT) && sudo chown \"\$$USER\": $(TORCH_ROOT)"; exit 1; fi; \
	set -e; mkdir -p "$(TORCH_ROOT)/download"; \
	sum=; [ -e "$(TORCH_FILE)" ] && sum=$$(sha256sum "$(TORCH_FILE)" | cut -d' ' -f1); \
	if [ "$$sum" = "$(TORCH_SHA256)" ]; then \
	    echo "using the download already at $(TORCH_FILE)"; \
	else \
	    echo "downloading torch $(TORCH_VERSION) (about 6 GB) to $(TORCH_FILE)"; \
	    curl -L --fail -C - -o "$(TORCH_FILE)" "$(TORCH_URL)"; \
	    sum=$$(sha256sum "$(TORCH_FILE)" | cut -d' ' -f1); \
	    [ "$$sum" = "$(TORCH_SHA256)" ] || { echo "sha256 mismatch: got $$sum, pinned $(TORCH_SHA256)"; exit 1; }; \
	fi; \
	echo "unpacking (13 GB)"; \
	mkdir "$(TORCH_ROOT)/unpack-$(TORCH_VERSION)"; \
	unzip -q "$(TORCH_FILE)" -d "$(TORCH_ROOT)/unpack-$(TORCH_VERSION)"; \
	mv "$(TORCH_ROOT)/unpack-$(TORCH_VERSION)/libtorch" "$(TORCH_HOME)"; \
	rmdir "$(TORCH_ROOT)/unpack-$(TORCH_VERSION)"; \
	for lib in libtorch.so libtorch_cpu.so libtorch_hip.so libc10.so libc10_hip.so; do \
	    ldd "$(TORCH_HOME)/lib/$$lib" >/dev/null 2>&1 || { \
	        echo "$(TORCH_HOME)/lib/$$lib cannot be loaded on this system: this torch package is not usable here"; exit 1; }; \
	done; \
	echo "torch $(TORCH_VERSION) is at $(TORCH_HOME); the download stays in $(TORCH_ROOT)/download"; \
	if [ "$(TORCH_DIR)" != "$(TORCH_HOME)" ]; then \
	    echo "note: the build still uses TORCH_DIR=$(TORCH_DIR) (set in local.mk): remove that line to use this one"; fi
