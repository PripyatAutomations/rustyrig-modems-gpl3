# Standalone GPL-3+ RustyRig decoder processes (never linked into GPLv2 core).
.DEFAULT_GOAL := all
CC ?= cc
CXX ?= c++
GIT ?= git
CFLAGS ?= -O2 -Wall -Wextra
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++20
CPPFLAGS ?=
LDFLAGS ?=
LDLIBS ?= -lm
PREFIX ?= /usr
PKG_CONFIG ?= pkg-config
WITH_GNURADIO ?= no
GR_PACKAGES := gnuradio-runtime gnuradio-blocks gnuradio-analog
GR_WORKERDIR ?= $(PREFIX)/libexec/rustyrig
MODEMDIR ?= $(PREFIX)/libexec/rustyrig/modems
OLIVIA_SRC ?= ext/olivia-modem
PSK_SRC ?= ext/libpsk
PSK_NAMES := varicode fir costas timing viterbi tx rx
PSK_OBJECTS := $(addprefix build/psk/,$(addsuffix .o,$(PSK_NAMES)))
PSK_SOURCE_FILES := $(addprefix $(PSK_SRC)/src/,$(addsuffix .c,$(PSK_NAMES)))
# Never let GNU Make delete cloned upstream source files as intermediates.
.SECONDARY: $(PSK_SOURCE_FILES) $(OLIVIA_SRC)/src/oliviamodem.cpp
PARALLEL ?= $(shell nproc 2>/dev/null || echo 1)

.PHONY: all fetch test install clean deb
# Individual worker choices are an allowlist, not a TX permission switch.
RR_GPL3_WORKERS ?= domino contestia throb olivia psk ifkp fsq rsid pi4 wspr
RR_GPL3_VALID := domino contestia throb olivia psk ifkp fsq rsid pi4 wspr
ifneq ($(strip $(filter-out $(RR_GPL3_VALID),$(RR_GPL3_WORKERS))),)
$(error Unsupported GPL3 modem(s): $(filter-out $(RR_GPL3_VALID),$(RR_GPL3_WORKERS)))
endif
all: $(addprefix rrmodem-,$(RR_GPL3_WORKERS))
ifeq ($(WITH_GNURADIO),yes)
all: rrgnuradio
endif

# Separately licensed GPLv3 process. The core never links GNU Radio.
# Nothing here introduces a GNU Radio dependency in the default build.
.PHONY: test-gnuradio-wire test-gnuradio
rrgnuradio: gnuradio/rrgnuradio.cpp gnuradio/wire.hpp
	@$(PKG_CONFIG) --atleast-version=3.10 gnuradio-runtime && \
	  $(PKG_CONFIG) --exists $(GR_PACKAGES) || \
	  { echo "rrgnuradio requires GNU Radio 3.10 development packages (gnuradio-dev)" >&2; exit 1; }
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(shell $(PKG_CONFIG) --cflags $(GR_PACKAGES)) \
	  -pthread -o "$@" gnuradio/rrgnuradio.cpp \
	  $(LDFLAGS) $(shell $(PKG_CONFIG) --libs $(GR_PACKAGES))

build/tests/gnuradio-wire: tests/gnuradio_wire.cpp gnuradio/wire.hpp
	@mkdir -p build/tests
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -Wall -Wextra -Werror -o "$@" tests/gnuradio_wire.cpp

test-gnuradio-wire: build/tests/gnuradio-wire
	./build/tests/gnuradio-wire

test-gnuradio: rrgnuradio test-gnuradio-wire
	python3 tests/gnuradio_worker.py ./rrgnuradio


# External dependency is GPL-3+ licensed Jalocha/Olivia source; never vendor
# it into the GPLv2 application, and never overwrite an existing checkout.
fetch:
	@if test ! -d "$(PSK_SRC)/.git"; then \
	  if test -e "$(PSK_SRC)"; then \
	    echo "Existing non-Git PSK directory: $(PSK_SRC)" >&2; exit 1; \
	  fi; \
	  mkdir -p "$(dir $(PSK_SRC))"; \
	  $(GIT) clone --depth=1 https://github.com/jfrancis42/libpsk.git "$(PSK_SRC)"; \
	fi; \
	for file in $(PSK_NAMES); do \
	  if test ! -f "$(PSK_SRC)/src/$$file.c"; then \
	    if $(GIT) -C "$(PSK_SRC)" ls-files --error-unmatch "src/$$file.c" >/dev/null 2>&1; then \
	      $(GIT) -C "$(PSK_SRC)" restore --source=HEAD --worktree -- "src/$$file.c"; \
	    fi; \
	    test -f "$(PSK_SRC)/src/$$file.c" || exit 1; \
	  fi; \
	done
	@if test ! -f "$(OLIVIA_SRC)/src/oliviamodem.cpp"; then \
	  if test -e "$(OLIVIA_SRC)"; then \
	    echo "Incomplete source: $(OLIVIA_SRC)" >&2; exit 1; \
	  fi; \
	  mkdir -p "$(dir $(OLIVIA_SRC))"; \
	  $(GIT) clone --depth=1 https://github.com/jfrancis42/olivia-modem.git "$(OLIVIA_SRC)"; \
	fi

# Resolve source prerequisites after the serialized fetch recipe.
# GNU Make otherwise errors before evaluating order-only fetch targets.
$(PSK_SRC)/src/%.c: | fetch
	@test -f "$@" || { echo "Missing libpsk source: $@" >&2; exit 1; }
$(OLIVIA_SRC)/src/oliviamodem.cpp: | fetch
	@test -f "$@" || { echo "Missing Olivia source: $@" >&2; exit 1; }

build/psk/%.o: $(PSK_SRC)/src/%.c | fetch
	@mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -I"$(PSK_SRC)/include" -I"$(PSK_SRC)/src" -c -o "$@" "$<"

build/libpsk.a: $(PSK_OBJECTS)
	ar rcs "$@" $^

rrmodem-psk: psk/rrmodem-psk.c common/pcm-input.h build/libpsk.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -pthread -I"$(PSK_SRC)/include" $(LDFLAGS) -o "$@" "$<" build/libpsk.a $(LDLIBS)

build/olivia/oliviamodem.o: $(OLIVIA_SRC)/src/oliviamodem.cpp | fetch
	@mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" -c -o "$@" "$<"

build/liboliviamodem.a: build/olivia/oliviamodem.o
	ar rcs "$@" "$<"

rrmodem-olivia: olivia/rrmodem-olivia.cpp common/pcm-input.h build/liboliviamodem.a
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" build/liboliviamodem.a $(LDLIBS)

rrmodem-wspr: wspr/rrmodem-wspr.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic $(LDFLAGS) -o "$@" "$<" -lm

rrmodem-pi4: pi4/rrmodem-pi4.c pi4/pi4-symbols.h common/rx-rate.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

build/tests/pi4-symbols: tests/pi4_symbols.c pi4/pi4-symbols.h
	@mkdir -p build/tests
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror -o "$@" "$<"

rrmodem-rsid: rsid/rrmodem-rsid.c rsid/rsid-catalog.h common/rx-rate.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-ifkp: ifkplus/rrmodem-ifkplus.c ifkplus/ifkplus-varicode.h common/rx-rate.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-fsq: ifkplus/rrmodem-ifkplus.c ifkplus/ifkplus-varicode.h common/rx-rate.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DRR_FSQ_WORKER=1 -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-throb: throb/rrmodem-throb.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-domino: domino/rrmodem-domino.c domino/domino-varicode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-contestia: contestia/rrmodem-contestia.cpp common/rx-rate.h | fetch
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

build/tests/pcm-rate: tests/pcm_rate.c common/rx-rate.h
	@mkdir -p "$(@D)"
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

build/tests/contestia-fixture: tests/contestia_fixture.cpp | fetch
	@mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

test-wspr: rrmodem-wspr
	python3 tests/wspr_worker.py ./rrmodem-wspr

test: test-gnuradio-wire rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia rrmodem-psk rrmodem-ifkp rrmodem-fsq rrmodem-rsid rrmodem-pi4 build/tests/contestia-fixture build/tests/pcm-rate build/tests/pi4-symbols
		./rrmodem-olivia 8 500 4</dev/null </dev/null >/dev/null
	./rrmodem-psk BPSK31 1500 4</dev/null </dev/null >/dev/null
	./build/tests/pcm-rate
	python3 tests/psk_worker.py ./rrmodem-psk
	python3 tests/domino_worker.py ./rrmodem-domino
	python3 tests/throb_worker.py ./rrmodem-throb
	python3 tests/ifkplus_worker.py ./rrmodem-ifkp ./rrmodem-fsq
	python3 tests/rsid_worker.py ./rrmodem-rsid
	./build/tests/pi4-symbols
	python3 tests/pi4_worker.py ./rrmodem-pi4
	python3 tests/wspr_worker.py ./rrmodem-wspr
	python3 tests/contestia_worker.py ./rrmodem-contestia ./build/tests/contestia-fixture

install: all
	install -d "$(DESTDIR)$(MODEMDIR)"
	@set -e; for worker in $(RR_GPL3_WORKERS); do \
	  install -m 0755 "rrmodem-$$worker" "$(DESTDIR)$(MODEMDIR)/"; \
	done
	perl packaging/select-workers.pl packaging/workers.json "$(DESTDIR)$(PREFIX)/share/rustyrig/modems/gpl3-workers.json" $(RR_GPL3_WORKERS)
ifeq ($(WITH_GNURADIO),yes)
	install -Dm0755 rrgnuradio "$(DESTDIR)$(GR_WORKERDIR)/rrgnuradio"
endif


clean:
	rm -rf build rrgnuradio rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia rrmodem-psk rrmodem-ifkp rrmodem-fsq rrmodem-rsid rrmodem-pi4 rrmodem-wspr

# rrpk expects make deb and a .changes manifest in the source parent.
deb:
	dpkg-buildpackage $(if $(filter 1,$(RRPK_INCREMENTAL_PACKAGE)),-nc,) -b -us -uc
	sh debian/clean-generated.sh

.PHONY: distclean debclean
distclean: clean debclean

debclean:
	sh debian/clean-generated.sh
