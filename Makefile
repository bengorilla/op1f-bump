# bump: the portable DSP, its host harness, and the pack.
#   make            check the DSP, then build the harness (build/or_harness)
#   make check      the DSP alone: freestanding, no floating point, no 64-bit types, no division
#   make wavs       render the standard set into wav/
#   make tables     regenerate dsp/or_tables.* (tools/gen_tables.py)

CXX ?= clang++
DSP_SRC := dsp/or_engine.cpp dsp/or_kick.cpp dsp/or_fm.cpp dsp/or_skin.cpp dsp/or_hat.cpp dsp/or_tables.cpp
DSP_HDR := dsp/or_engine.h dsp/or_fixed.h dsp/or_tables.h
WARN := -Wall -Wextra -Wshadow -Werror
# Freestanding, as on the unit: no standard headers. Floating point, 64-bit types and division are caught by
# tools/dsp_lint.py (Apple clang does not reject floats under -mgeneral-regs-only, so the lint is the guard).
STRICT := -std=c++11 -O2 -ffreestanding -fno-exceptions -fno-rtti -nostdinc -nostdinc++ $(WARN)

all: check build/or_harness

build:
	mkdir -p build

check: $(DSP_SRC) $(DSP_HDR) | build
	@for f in $(DSP_SRC); do $(CXX) $(STRICT) -c $$f -o build/strict_$$(basename $$f .cpp).o || exit 1; done
	@python3 tools/dsp_lint.py $(DSP_SRC) $(DSP_HDR)
	@$(CXX) $(STRICT) -c pack/or_page.cpp -o build/strict_or_page.o
	@echo "check: DSP builds freestanding, with no floating point, 64-bit types or division"

build/or_harness: harness/or_harness.cpp $(DSP_SRC) $(DSP_HDR) | build
	$(CXX) -std=c++17 -O2 $(WARN) -Wno-shadow harness/or_harness.cpp $(DSP_SRC) -o $@

wavs: build/or_harness
	mkdir -p wav
	build/or_harness all wav

tables:
	python3 tools/gen_tables.py

.PHONY: all check wavs tables

# The harness with the undefined-behaviour sanitiser: any signed overflow, bad shift or out-of-bounds index in the
# DSP stops it with the file and line. Runs the self-test and the standard set.
sanitize: | build
	$(CXX) -std=c++17 -O1 -g -fsanitize=undefined,integer -fno-sanitize=unsigned-integer-overflow,unsigned-shift-base,implicit-integer-sign-change,implicit-unsigned-integer-truncation -fno-sanitize-recover=all $(WARN) -Wno-shadow harness/or_harness.cpp $(DSP_SRC) -o build/or_harness_ubsan
	build/or_harness_ubsan selftest
	mkdir -p build/ubsan_wav
	build/or_harness_ubsan all build/ubsan_wav > /dev/null

.PHONY: sanitize

# The pack, with open-field's tools and the pinned Blackfin toolchain (ref/open-field/open-xy/local/toolchain).
# The tools run from open-field's root, so the recipe names our sources as ../../dsp/... The card's generated
# source has the recipe's absolute path in its first comment: it is put back to a relative one.
OF := ref/open-field
PACK := out/bump.pack
pack: check
	mkdir -p out
	rm -f "$(PACK)"
	cd $(OF) && python3 -I tools/pack_build.py card --recipe ../../pack/recipe.json --out ../../pack/bump_card.s > /dev/null
	python3 -I tools/scrub_card.py pack/bump_card.s
	cd $(OF) && python3 -I tools/pack_build.py build3 --recipe ../../pack/recipe.json --profile profiles/op1f-1.7.3.json --out "../../$(PACK)" | grep -v '^  bfin'
	cd $(OF) && python3 -I tools/pack_build.py check --pack "../../$(PACK)" | grep -E '^(wants|card|stock)'
	shasum -a 256 "$(PACK)"

.PHONY: pack

# The T1 page, run on this computer: pack/or_page.cpp as the pack builds it, drawn into a framebuffer through a
# scripted sequence (tools/page_sim.cpp), then out/page.gif and out/page.png.
build/page_sim: tools/page_sim.cpp pack/or_page.cpp pack/or_page.h pack/or_gear_tables.h $(DSP_HDR) | build
	python3 tools/gen_gears.py > /dev/null
	$(CXX) -std=c++17 -O2 $(WARN) -Wno-shadow tools/page_sim.cpp pack/or_page.cpp dsp/or_tables.cpp -o $@

page: build/page_sim
	mkdir -p out
	build/page_sim build/page_frames.bin
	python3 tools/page_gif.py build/page_frames.bin out/page.gif out/page.png

gears:
	python3 tools/gen_gears.py

.PHONY: page gears
