# Pure-C Lattice interpreter and double-clickable macOS application.
#
#   make               build lattice-c and Lattice-C.app in this folder
#   make clean         remove local objects and both products
#   make test          build, then run the C and terminal interaction tests
#
# No Cargo, Swift, Rust, shell launcher or host document is needed at runtime.

CC ?= clang
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
# macOS main threads default to an 8 MiB stack.  The language's 1000-call
# recursion limit needs headroom for the C evaluator frames as well.
LDFLAGS += -Wl,-stack_size,0x2000000

BUILD := build
BIN := lattice-c
APP := Lattice-C.app
APP_BIN := $(APP)/Contents/MacOS/LatticeC
INFO := $(APP)/Contents/Info.plist

CORE_SRC := src/lattice.c
CLI_SRC := src/cli.c
APP_SRC := src/app.c
CORE_OBJ := $(BUILD)/lattice.o
CLI_OBJ := $(BUILD)/cli.o
APP_OBJ := $(BUILD)/app.o

.PHONY: all app cli clean test

all: $(BIN) $(APP)

cli: $(BIN)

app: $(APP)

$(BUILD):
	mkdir -p $(BUILD)

$(CORE_OBJ): $(CORE_SRC) include/lattice.h src/examples_embed.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $(CORE_SRC) -o $@

$(CLI_OBJ): $(CLI_SRC) include/lattice.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $(CLI_SRC) -o $@

$(APP_OBJ): $(APP_SRC) include/lattice.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $(APP_SRC) -o $@

$(BIN): $(CORE_OBJ) $(CLI_OBJ)
	$(CC) $(LDFLAGS) $(CORE_OBJ) $(CLI_OBJ) -o $@
	chmod +x $@

$(APP_BIN): $(CORE_OBJ) $(APP_OBJ)
	mkdir -p $(APP)/Contents/MacOS
	$(CC) $(LDFLAGS) $(CORE_OBJ) $(APP_OBJ) -framework Cocoa -o $@

$(INFO): Info.plist
	mkdir -p $(APP)/Contents
	cp Info.plist $@

$(APP): $(APP_BIN) $(INFO)
	printf 'APPL????' > $(APP)/Contents/PkgInfo
	codesign --force --sign - $(APP) >/dev/null 2>&1 || true
	touch $@

clean:
	rm -rf $(BUILD) $(BIN) $(APP)

test: all
	bash tests/test.sh
