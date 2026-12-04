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
MODEMDIR ?= $(PREFIX)/libexec/rustyrig/modems
OLIVIA_SRC ?= ext/olivia-modem
PARALLEL ?= $(shell nproc 2>/dev/null || echo 1)

.PHONY: all fetch test install clean deb
all: rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia

# External dependency is GPL-3+ licensed Jalocha/Olivia source; never vendor
# it into the GPLv2 application, and never overwrite an existing checkout.
fetch:
	@if test ! -f "$(OLIVIA_SRC)/src/oliviamodem.cpp"; then \
	  if test -e "$(OLIVIA_SRC)"; then \
	    echo "Incomplete source: $(OLIVIA_SRC)" >&2; exit 1; \
	  fi; \
	  mkdir -p "$(dir $(OLIVIA_SRC))"; \
	  $(GIT) clone --depth=1 https://github.com/jfrancis42/olivia-modem.git "$(OLIVIA_SRC)"; \
	fi

build/olivia/oliviamodem.o: $(OLIVIA_SRC)/src/oliviamodem.cpp | fetch
	@mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" -c -o "$@" "$<"

build/liboliviamodem.a: build/olivia/oliviamodem.o
	ar rcs "$@" "$<"

rrmodem-olivia: olivia/rrmodem-olivia.cpp common/pcm-input.h build/liboliviamodem.a
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" build/liboliviamodem.a $(LDLIBS)

rrmodem-throb: throb/rrmodem-throb.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-domino: domino/rrmodem-domino.c domino/domino-varicode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=gnu11 $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

rrmodem-contestia: contestia/rrmodem-contestia.cpp | fetch
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

build/tests/contestia-fixture: tests/contestia_fixture.cpp | fetch
	@mkdir -p "$(@D)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -I"$(OLIVIA_SRC)/include" $(LDFLAGS) -o "$@" "$<" $(LDLIBS)

test: rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia build/tests/contestia-fixture
		./rrmodem-olivia 8 500 4</dev/null >/dev/null
	python3 tests/domino_worker.py ./rrmodem-domino
	python3 tests/throb_worker.py ./rrmodem-throb
	python3 tests/contestia_worker.py ./rrmodem-contestia ./build/tests/contestia-fixture

install: all
	install -d "$(DESTDIR)$(MODEMDIR)"
	install -m 0755 rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia "$(DESTDIR)$(MODEMDIR)/"

clean:
	rm -rf build rrmodem-domino rrmodem-contestia rrmodem-throb rrmodem-olivia

# rrpk expects make deb and a .changes manifest in the source parent.
deb:
	dpkg-buildpackage -b -us -uc
