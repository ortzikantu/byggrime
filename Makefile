CC = clang
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

BUILD_DIR = build
BINARY = $(BUILD_DIR)/byggrime
OBJ_DIR = $(BUILD_DIR)/obj
PROTO_DIR = $(BUILD_DIR)/protocols
VERSION_FILE = version
VERSION := $(shell cat $(VERSION_FILE))
PROTOCOLS = input-method-unstable-v2 virtual-keyboard-unstable-v1
PROTO_SRC = $(addprefix $(PROTO_DIR)/,$(addsuffix -protocol.c,$(PROTOCOLS)))
PROTO_HDR = $(addprefix $(PROTO_DIR)/,$(addsuffix -client-protocol.h,$(PROTOCOLS)))
PROTO_OBJ = $(addprefix $(OBJ_DIR)/,$(addsuffix -protocol.o,$(PROTOCOLS)))
OBJ = $(OBJ_DIR)/main.o $(OBJ_DIR)/im.o $(PROTO_OBJ)
SCHEME_FILES = byggrime_pinyin.schema.yaml byggrime_zirjma.schema.yaml
CONFIG_DIR = $(HOME)/.config/byggrime
RIME_DATA_DIR = $(HOME)/.local/share/byggrime
BIN_DIR = $(HOME)/.local/bin
PKGS = wayland-client xkbcommon rime freetype2

CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -I. -I$(BUILD_DIR) -Wall -Wextra -Wno-unused-parameter
CFLAGS += -DBYGGRIME_VERSION=\"$(VERSION)\"
CFLAGS += $(shell $(PKG_CONFIG) --cflags $(PKGS))
LDLIBS = $(shell $(PKG_CONFIG) --libs $(PKGS))

all: $(BINARY)

$(BINARY): $(OBJ) | $(BUILD_DIR)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

$(OBJ_DIR)/%.o: %.c $(VERSION_FILE) rime.h $(PROTO_HDR) | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PROTO_OBJ): $(OBJ_DIR)/%-protocol.o: $(PROTO_DIR)/%-protocol.c | $(OBJ_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(PROTO_HDR): $(PROTO_DIR)/%-client-protocol.h: protocols/%.xml | $(PROTO_DIR)
	$(WAYLAND_SCANNER) client-header $< $@

$(PROTO_SRC): $(PROTO_DIR)/%-protocol.c: protocols/%.xml | $(PROTO_DIR)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD_DIR) $(OBJ_DIR) $(PROTO_DIR):
	mkdir -p $@

clean:
	rm -rf $(BUILD_DIR)

install: all
	install -d "$(CONFIG_DIR)" "$(RIME_DATA_DIR)" "$(BIN_DIR)"
	test -e "$(CONFIG_DIR)/config" || \
		install -m 644 config.example "$(CONFIG_DIR)/config"
	for file in $(SCHEME_FILES); do \
		if ! cmp -s "rime/$$file" "$(RIME_DATA_DIR)/$$file"; then \
			install -m 644 "rime/$$file" "$(RIME_DATA_DIR)/$$file"; \
		fi; \
	done
	install -m 755 "$(BINARY)" "$(BIN_DIR)/byggrime"
	sh scripts/install-bash-path.sh

.PHONY: all clean install
