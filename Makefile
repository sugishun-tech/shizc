SHELL := /bin/sh
.DEFAULT_GOAL := all
CC ?= cc
PREFIX ?= /usr
DATADIR ?= $(PREFIX)/share/shizc
LIBEXECDIR ?= $(PREFIX)/libexec
BUILD ?= build
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
override CPPFLAGS += -Iinclude -Isrc -D_FORTIFY_SOURCE=3 -DSHIZC_DATA_DIR='"$(DATADIR)"' -DSHIZC_LIBEXEC_DIR='"$(LIBEXECDIR)"' -DSHIZC_ICON='"$(PREFIX)/share/icons/hicolor/scalable/apps/shizc.svg"'
CFLAGS ?= -O3 -g
override CFLAGS += -std=c17 -Wall -Wextra -Wpedantic -Wformat=2 -Wshadow -Wstrict-prototypes -fstack-protector-strong -fPIE -fno-common
override LDFLAGS += -Wl,-z,relro,-z,now -pie
ifeq ($(SANITIZE),1)
override CFLAGS := $(filter-out -O3,$(CFLAGS)) -O1 -fno-omit-frame-pointer -fsanitize=address,undefined
override LDFLAGS += -fsanitize=address,undefined
else
override CFLAGS += -flto
override LDFLAGS += -flto
endif
IBUS_CFLAGS = $(shell $(PKG_CONFIG) --cflags ibus-1.0 2>/dev/null)
IBUS_LIBS = $(shell $(PKG_CONFIG) --libs ibus-1.0 2>/dev/null)
CONFIG_TARGETS := shizc ibus-engine-shizc dictc test_input test_session test_session_edit test_engine test_corpus test_sandbox test_cli test_dictc bench bench_input bench_latency test_gio_sandbox test_ibus test_ibus_address test_startup test_real_ibus
$(addprefix $(BUILD)/,$(CONFIG_TARGETS)): $(BUILD)/build.config
CORE := $(BUILD)/engine.o $(BUILD)/input.o
RUNTIME := $(CORE) $(BUILD)/sandbox.o
# A missing shard must not silently drop vocabulary or leave an old .dat in use.
BUNDLED_DICT := $(foreach n,0 1 2 3 4 5 6 7 8 9,data/dictionary0$(n).txt)
DICT_TEXT := $(sort $(BUNDLED_DICT) $(wildcard data/dictionary[0-9][0-9].txt))
.PHONY: all core ibus check check-core check-corpus check-scripts check-sanitize check-integration check-desktop benchmark clean install uninstall deb update-dictionary FORCE
all: core ibus
define BUILD_CONFIGURATION
CC=$(CC)
CPPFLAGS=$(CPPFLAGS)
CFLAGS=$(CFLAGS)
LDFLAGS=$(LDFLAGS)
IBUS_CFLAGS=$(IBUS_CFLAGS)
IBUS_LIBS=$(IBUS_LIBS)
endef
FORCE:
$(BUILD)/build.config: FORCE | $(BUILD)
	$(file >$@.new,$(BUILD_CONFIGURATION))
	@if ! cmp -s $@.new $@; then mv $@.new $@; else rm -f $@.new; fi

core: $(BUILD)/shizc $(BUILD)/shizc.dat
ibus: $(BUILD)/ibus-engine-shizc
$(BUILD):
	mkdir -p $@
$(BUILD)/%.o: src/%.c include/shizc.h $(BUILD)/build.config | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/engine.o: src/dict_format.h
$(BUILD)/session.o: include/session.h
$(BUILD)/ibus.o: src/ibus.c include/shizc.h include/session.h $(BUILD)/build.config | $(BUILD)
	@$(PKG_CONFIG) --exists ibus-1.0 || { printf '%s\n' 'Install libibus-1.0-dev and pkg-config, or build CLI only: make core'; exit 1; }
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/startup.o: src/startup.c include/shizc_startup.h include/shizc.h $(BUILD)/build.config | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) -MMD -MP -c $< -o $@
$(BUILD)/shizc: $(BUILD)/main.o $(RUNTIME)
	$(CC) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/ibus-engine-shizc: $(BUILD)/ibus.o $(BUILD)/startup.o $(BUILD)/session.o $(RUNTIME)
	$(CC) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) $(IBUS_LIBS) -o $@
$(BUILD)/dictc: tools/dictc.c src/dict_format.h include/shizc.h $(BUILD)/input.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) tools/dictc.c $(BUILD)/input.o $(LDFLAGS) -o $@
$(BUILD)/shizc.dat: $(BUILD)/dictc data/connection.txt $(DICT_TEXT)
	$(BUILD)/dictc $@ data/connection.txt $(DICT_TEXT)
$(BUILD)/test_input: tests/test_input.c $(BUILD)/input.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/test_session: tests/test_session.c $(BUILD)/session.o $(CORE) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/test_session_edit: tests/test_session_edit.c $(BUILD)/session.o $(CORE) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/test_dictc: tests/test_dictc.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) $(LDFLAGS) -o $@
$(BUILD)/test_cli: tests/test_cli.c include/shizc.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) $(LDFLAGS) -o $@
$(BUILD)/test_engine: tests/test_engine.c $(CORE) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -Wl,--wrap=clock_gettime -o $@
$(BUILD)/test_corpus: tests/test_corpus.c src/dict_format.h $(CORE) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
check-corpus: $(BUILD)/test_corpus $(BUILD)/shizc.dat
	$(BUILD)/test_corpus $(BUILD)/shizc.dat
$(BUILD)/test_sandbox: tests/test_sandbox.c $(BUILD)/sandbox.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -pthread $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/bench: tools/bench.c $(RUNTIME) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/bench_input: tools/bench_input.c $(BUILD)/session.o $(CORE) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
$(BUILD)/bench_latency: tools/bench_latency.c $(BUILD)/session.o $(RUNTIME) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) -o $@
benchmark: $(BUILD)/bench $(BUILD)/bench_input $(BUILD)/bench_latency $(BUILD)/shizc.dat
	$(BUILD)/bench $(BUILD)/shizc.dat 1000
	$(BUILD)/bench_input
	$(BUILD)/bench_latency $(BUILD)/shizc.dat
$(BUILD)/fixture.dat: $(BUILD)/dictc tests/fixtures/connection.txt tests/fixtures/dictionary.txt
	$(BUILD)/dictc $@ tests/fixtures/connection.txt tests/fixtures/dictionary.txt
check-core: $(BUILD)/test_dictc $(BUILD)/test_cli $(BUILD)/shizc $(BUILD)/fixture.dat $(BUILD)/test_input $(BUILD)/test_session $(BUILD)/test_session_edit $(BUILD)/test_engine $(BUILD)/test_sandbox $(BUILD)/shizc.dat
	$(BUILD)/test_dictc $(BUILD)/dictc
	$(BUILD)/test_cli $(BUILD)/shizc $(BUILD)/shizc.dat
	$(BUILD)/test_input
	$(BUILD)/test_session $(BUILD)/shizc.dat
	$(BUILD)/test_session_edit
	$(BUILD)/test_engine $(BUILD)/shizc.dat $(BUILD)/fixture.dat
	$(BUILD)/test_sandbox
$(BUILD)/test_gio_sandbox: tests/test_gio_sandbox.c $(BUILD)/sandbox.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(shell $(PKG_CONFIG) --cflags gio-2.0) $(filter %.c %.o,$^) $(LDFLAGS) $(shell $(PKG_CONFIG) --libs gio-2.0) -o $@
$(BUILD)/ibus-test.o: src/ibus.c include/shizc.h include/shizc_ibus.h include/session.h $(BUILD)/build.config | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) -DSHIZC_IBUS_NO_MAIN -MMD -MP -c $< -o $@
$(BUILD)/test_ibus: tests/test_ibus.c $(BUILD)/ibus-test.o $(BUILD)/session.o $(RUNTIME) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) $(IBUS_LIBS) -o $@
$(BUILD)/test_ibus_address: tests/test_ibus_address.c $(BUILD)/startup.o $(BUILD)/sandbox.o | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) $(IBUS_LIBS) -o $@
$(BUILD)/test_startup: tests/test_startup.c $(BUILD)/startup.o $(BUILD)/ibus-test.o $(BUILD)/session.o $(RUNTIME) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) $(filter %.c %.o,$^) $(LDFLAGS) $(IBUS_LIBS) -o $@
$(BUILD)/test_real_ibus: tests/test_real_ibus.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(IBUS_CFLAGS) $< $(LDFLAGS) $(IBUS_LIBS) -o $@
check-integration: $(BUILD)/test_gio_sandbox $(BUILD)/test_ibus $(BUILD)/test_ibus_address $(BUILD)/test_startup $(BUILD)/shizc.dat
	$(BUILD)/test_ibus_address
	$(BUILD)/test_startup $(BUILD)/shizc.dat
	$(BUILD)/test_gio_sandbox
	$(BUILD)/test_ibus $(BUILD)/shizc.dat
check-scripts:
	$(PYTHON) tools/generate_romaji.py --check
	$(PYTHON) tools/generate_romaji.py --reverse --check
	$(PYTHON) tests/test_romaji_table.py
	$(PYTHON) tests/test_release.py
	$(PYTHON) -m unittest discover -s tests -p 'test_update_mozc_dictionary.py'
check: check-core check-integration check-scripts
update-dictionary:
	$(PYTHON) tools/update_mozc_dictionary.py
check-desktop: $(BUILD)/test_real_ibus $(BUILD)/ibus-engine-shizc $(BUILD)/shizc.dat
	@status=0; sh tests/test_desktop.sh $(BUILD)/test_real_ibus $(BUILD)/ibus-engine-shizc $(BUILD)/shizc.dat || status=$$?; \
	if [ "$$status" -eq 77 ]; then printf '%s\n' 'SKIP: real-daemon input test was not run'; else exit "$$status"; fi
check-sanitize:
	ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 $(MAKE) BUILD=build-sanitize SANITIZE=1 check
DOCS := $(sort $(wildcard docs/*.md docs/*.txt docs/*.json))
install: all
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(DATADIR) $(DESTDIR)$(PREFIX)/share/ibus/component $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps $(DESTDIR)$(PREFIX)/share/doc/shizc
	install -m 0755 $(BUILD)/shizc $(DESTDIR)$(PREFIX)/bin/shizc
	install -m 0755 $(BUILD)/ibus-engine-shizc $(DESTDIR)$(LIBEXECDIR)/ibus-engine-shizc
	install -m 0644 $(BUILD)/shizc.dat $(DESTDIR)$(DATADIR)/shizc.dat
	sed -e 's|@LIBEXECDIR@|$(LIBEXECDIR)|g' -e 's|@PREFIX@|$(PREFIX)|g' data/shizc.xml.in > $(DESTDIR)$(PREFIX)/share/ibus/component/shizc.xml
	chmod 0644 $(DESTDIR)$(PREFIX)/share/ibus/component/shizc.xml
	install -m 0644 assets/shizc.svg assets/shizc-symbolic.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/
	install -m 0644 LICENSE NOTICE LICENSE.mozc README.md CHANGELOG.md $(DESTDIR)$(PREFIX)/share/doc/shizc/
	install -d $(DESTDIR)$(PREFIX)/share/doc/shizc/docs
	install -m 0644 $(DOCS) $(DESTDIR)$(PREFIX)/share/doc/shizc/docs/
	install -d $(DESTDIR)$(PREFIX)/share/doc/shizc/upstream
	install -m 0644 data/upstream/* $(DESTDIR)$(PREFIX)/share/doc/shizc/upstream/
uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/shizc $(DESTDIR)$(LIBEXECDIR)/ibus-engine-shizc $(DESTDIR)$(PREFIX)/share/ibus/component/shizc.xml $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/shizc.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/apps/shizc-symbolic.svg
	rm -f $(DESTDIR)$(DATADIR)/shizc.dat
	rmdir $(DESTDIR)$(DATADIR) 2>/dev/null || true
	rm -f $(addprefix $(DESTDIR)$(PREFIX)/share/doc/shizc/,LICENSE NOTICE LICENSE.mozc README.md CHANGELOG.md security.md architecture.md data-format.md verification.md)
	rm -f $(addprefix $(DESTDIR)$(PREFIX)/share/doc/shizc/,$(DOCS))
	rmdir $(DESTDIR)$(PREFIX)/share/doc/shizc/docs 2>/dev/null || true
	rm -f $(addprefix $(DESTDIR)$(PREFIX)/share/doc/shizc/upstream/,$(notdir $(wildcard data/upstream/*)))
	rmdir $(DESTDIR)$(PREFIX)/share/doc/shizc/upstream 2>/dev/null || true
	rmdir $(DESTDIR)$(PREFIX)/share/doc/shizc 2>/dev/null || true
deb:
	+sh tools/package-deb.sh
clean:
	rm -rf build build-sanitize build-package stage dist
-include $(wildcard $(BUILD)/*.d)
