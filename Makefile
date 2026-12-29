# make          build everything
# make run      build and start it
# make test     build and run the tests (no window needed)
# make docs     write the HTML documentation again (open docs/index.html)
# make clean    delete everything that was built

CXX      ?= g++
INCLUDES  = -Isrc -Ithird_party/imgui -isystem third_party/partials -isystem third_party/stb
SDL_CFLAGS := $(shell pkg-config --cflags sdl3)
SDL_LIBS   := $(shell pkg-config --libs sdl3)
# -isystem instead of -I: don't warn about code in Guile's own headers.
GUILE_CFLAGS := $(patsubst -I%,-isystem %,$(shell pkg-config --cflags guile-3.0))
GUILE_LIBS   := $(shell pkg-config --libs guile-3.0)

# -MMD -MP makes the compiler note which headers each file uses, so that
# changing a header rebuilds the right files.
CXXFLAGS = -std=c++17 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -MMD -MP $(INCLUDES) $(SDL_CFLAGS) $(GUILE_CFLAGS)

IMGUI = imgui imgui_draw imgui_tables imgui_widgets imgui_stdlib
CORE  = theme audio recorder synth resonance analysis sampling effects player controls data boxes group script drawing engine document recovery commands listener notebook images png markdown emacs syntax help inspector wire_info canvas app
SCHEME = build/scheme/glider.go build/scheme/listener.go

CORE_OBJ  = $(CORE:%=build/%.o) $(IMGUI:%=build/%.o)
MAIN_OBJ  = build/main.o build/sound.o build/desktop.o build/imgui_impl_sdl3.o build/imgui_impl_sdlrenderer3.o

# The part after the | is needed, but isn't something to link into the program.
glider: $(CORE_OBJ) $(MAIN_OBJ) | $(SCHEME)
	$(CXX) $^ -o $@ $(SDL_LIBS) $(GUILE_LIBS) -lm

build/tests: build/test_main.o $(CORE_OBJ) | $(SCHEME)
	$(CXX) $^ -o $@ $(GUILE_LIBS) -lm

# The Scheme half, compiled ahead of time so we start quickly. listener.scm uses
# glider.scm, so it is compiled second, and told where to find it.
GUILD = GUILE_AUTO_COMPILE=0 guild compile -O2 -Wunbound-variable -Warity-mismatch
build/scheme/glider.go: scheme/glider.scm
	mkdir -p build/scheme
	$(GUILD) -o $@ $<
build/scheme/listener.go: scheme/listener.scm build/scheme/glider.go
	GUILE_LOAD_COMPILED_PATH=build/scheme $(GUILD) -L scheme -o $@ $<
all: glider $(SCHEME)

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.o: third_party/imgui/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/test_main.o: tests/test_main.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build:
	mkdir -p build

run: all
	./glider

# In several parts at once, each a separate program so they can't disturb each other. `wait`
# with a process number reports whether that one passed.
TEST_PARTS = sound examples notebook cells rest
test: build/tests $(SCHEME)
	@pids=; for part in $(TEST_PARTS); do ./build/tests $$part & pids="$$pids $$!"; done; \
	failed=0; for pid in $$pids; do wait $$pid || failed=1; done; exit $$failed

# The docs are gathered from the program itself, so this is most of the program with a
# different main. What it writes is kept in git, so that you can read it without building.
build/make_docs.o: docs/make.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/make_docs: build/make_docs.o $(CORE_OBJ) | $(SCHEME)
	$(CXX) $^ -o $@ $(GUILE_LIBS) -lm
docs: build/make_docs $(SCHEME)
	./build/make_docs

clean:
	rm -rf build glider

.DEFAULT_GOAL := all
.PHONY: all run test docs clean
-include $(wildcard build/*.d)
