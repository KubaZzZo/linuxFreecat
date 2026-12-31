CXXFLAGS += -std=c++17 -Os -Wall -Wextra -pthread
ifdef SYS
I=$(SYS)/include
L=$(SYS)/lib/x86_64-linux-gnu
CPPFLAGS += -I$(I) -I$(I)/libayatana-appindicator3-0.1 -I$(I)/x86_64-linux-gnu -I$(L)/glib-2.0/include $(addprefix -I$(I)/,gtk-3.0 glib-2.0 atk-1.0 pango-1.0 cairo harfbuzz gdk-pixbuf-2.0 freetype2)
LDLIBS += -L$(L) -Wl,-rpath-link,$(L) -l:libayatana-appindicator3.so.1 -l:libcairo.so.2 -l:libgdk_pixbuf-2.0.so.0 -l:libgtk-3.so.0 -l:libgdk-3.so.0 -l:libglib-2.0.so.0 -l:libgobject-2.0.so.0 -l:libgio-2.0.so.0 -l:libcurl.so.4 -l:libyaml-0.so.2 -l:libjson-c.so.5 -lmaxminddb
LDLIBS += -l:libatk-1.0.so.0
build/ui-check: LDLIBS += -l:libpango-1.0.so.0
else
PKGS=gtk+-3.0 ayatana-appindicator3-0.1 cairo libcurl yaml-0.1 json-c libmaxminddb
CPPFLAGS += $(shell pkg-config --cflags $(PKGS))
LDLIBS += $(shell pkg-config --libs $(PKGS))
endif

LDLIBS += -lcrypto
CPPFLAGS += -Isrc
.DEFAULT_GOAL := freecat
.PHONY: freecat tests ui-check subscription package

freecat: build/freecat
tests: build/tests
subscription: build/subscription
ui-check: build/ui-check
package: build/freecat
	sh scripts/package.sh

build:
	mkdir -p $@

headers := $(wildcard src/*.hpp)
build/freecat: src/freecat.cpp $(headers) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@

build/ui-check: src/freecat.cpp
build/tests build/ui-check build/subscription build/response-check build/wsl-check: build/%: tests/%.cpp $(headers) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDLIBS) -o $@
