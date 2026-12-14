# Makefile - thin front end for the CMake build.
# SPDX-License-Identifier: Apache-2.0

BUILD_DIR ?= build
BUILD_TYPE ?= Debug
GENERATOR ?= Ninja
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
CMAKE_FLAGS ?= -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)
FUZZ_DIR ?= build-fuzz
FUZZ_TIME ?= 60

.PHONY: all configure build test format format-check lint fuzz equiv corpus neorv32 clean

all: build

configure:
	cmake -S . -B $(BUILD_DIR) -G $(GENERATOR) $(CMAKE_FLAGS)

build: configure
	cmake --build $(BUILD_DIR) -j $(JOBS)

test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

format:
	find src tests \( -name '*.cpp' -o -name '*.hpp' \) -exec clang-format -i {} +

format-check:
	find src tests \( -name '*.cpp' -o -name '*.hpp' \) -exec clang-format --dry-run --Werror {} +

lint: configure
	find src -name '*.cpp' -exec clang-tidy -p $(BUILD_DIR) {} +

fuzz:
	CC=clang CXX=clang++ cmake -S . -B $(FUZZ_DIR) -G $(GENERATOR) -DCMAKE_BUILD_TYPE=Debug
	cmake --build $(FUZZ_DIR) --target fuzz_vhdl_parser -j $(JOBS)
	mkdir -p $(FUZZ_DIR)/corpus
	cp -n tests/vhdl/corpus/*.vhd $(FUZZ_DIR)/corpus/
	$(FUZZ_DIR)/tests/vhdl/fuzz_vhdl_parser $(FUZZ_DIR)/corpus -max_total_time=$(FUZZ_TIME)

# Cross-tool formal equivalence check (docs/PLAN.md section 8): needs
# ghdl, yosys and eqy on PATH (e.g. from oss-cad-suite), so this is not
# part of `test`.
equiv: build
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge --opt clocked-process=split

# Corpus statistics (docs/PLAN.md section 1), informational only, not a
# pass/fail gate like `test` -- see run_corpus.py's own doc comment.
corpus: build
	python3 tests/corpus/run_corpus.py $(BUILD_DIR)/src/driver/hdlbridge

# NEORV32 whole core: convert, elaborate and compare with the VHDL (docs/NEORV32_GAPS.md).
# Takes a checkout of the pinned commit, e.g. `make neorv32 NEORV32=~/neorv32`; slow.
neorv32: build
	python3 tests/neorv32/run_neorv32.py $(BUILD_DIR)/src/driver/hdlbridge $(NEORV32)

clean:
	rm -rf $(BUILD_DIR) $(FUZZ_DIR)
