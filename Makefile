# make          build ./glider
# make run      build and start it
# make test     build and run the tests (no window needed)
# make clean    delete everything that was built

CXX      ?= g++
CC       ?= gcc
INCLUDES  = -Isrc -Ithird_party/imgui -Ithird_party/s7
SDL_CFLAGS := $(shell pkg-config --cflags sdl3)
SDL_LIBS   := $(shell pkg-config --libs sdl3)

# -MMD -MP makes the compiler note which headers each file uses, so that
# changing a header rebuilds the right files.
CXXFLAGS = -std=c++17 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -MMD -MP $(INCLUDES) $(SDL_CFLAGS)
CFLAGS   = -O2 -MMD -MP $(INCLUDES)

IMGUI = imgui imgui_draw imgui_tables imgui_widgets imgui_stdlib
CORE  = theme boxes patch engine document canvas app

CORE_OBJ  = $(CORE:%=build/%.o) $(IMGUI:%=build/%.o) build/s7.o
MAIN_OBJ  = build/main.o build/imgui_impl_sdl3.o build/imgui_impl_sdlrenderer3.o

glider: $(CORE_OBJ) $(MAIN_OBJ)
	$(CXX) $^ -o $@ $(SDL_LIBS) -ldl -lm

build/tests: build/test_main.o $(CORE_OBJ)
	$(CXX) $^ -o $@ -ldl -lm

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/%.o: third_party/imgui/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/test_main.o: tests/test_main.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@
build/s7.o: third_party/s7/s7.c | build
	$(CC) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

run: glider
	./glider

test: build/tests
	./build/tests

clean:
	rm -rf build glider

.PHONY: run test clean
-include $(wildcard build/*.d)
