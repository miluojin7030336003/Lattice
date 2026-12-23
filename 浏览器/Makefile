# Schermbrowser: native window + Schermtaal page renderer, linked with the
# public C API of the C Lattice interpreter.
#
#   make        build lattice-browser
#   make clean  remove local build products
#   make test   build and run the browser acceptance tests

CC ?= clang
RUSTC ?= rustc

BUILD := build
BIN := lattice-browser
SOURCE := 源码
PAGES := 页面
COMP := ../解释器/C语言版
CORE_OBJ := $(BUILD)/lattice.o
CORE_LIB := $(BUILD)/liblattice_core.a

.PHONY: all clean test

all: $(BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(CORE_OBJ): $(COMP)/src/lattice.c $(COMP)/include/lattice.h $(COMP)/src/examples_embed.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Wpedantic -I$(COMP)/include -c $(COMP)/src/lattice.c -o $@

$(CORE_LIB): $(CORE_OBJ)
	ar rcs $@ $<

$(BIN): $(CORE_LIB) $(wildcard $(SOURCE)/*.rs) $(wildcard $(PAGES)/*.scherm) $(wildcard ../示例/*.lat)
	$(RUSTC) --edition 2021 -O $(SOURCE)/main.rs -L native=$(BUILD) -l static=lattice_core -o $@
	chmod +x $@

test: all
	bash tests/test.sh

clean:
	rm -rf $(BUILD) $(BIN)
