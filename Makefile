# Makefile - thin front end for the CMake build.
# SPDX-License-Identifier: Apache-2.0

BUILD_DIR ?= build
BUILD_TYPE ?= Debug
GENERATOR ?= Ninja
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
CMAKE_FLAGS ?= -DCMAKE_BUILD_TYPE=$(BUILD_TYPE)
FUZZ_DIR ?= build-fuzz
FUZZ_TIME ?= 60
# Debian and Ubuntu install only the versioned names.
CLANG_FORMAT ?= $(shell command -v clang-format || echo clang-format-18)
CLANG_TIDY ?= $(shell command -v clang-tidy || echo clang-tidy-18)
# Else clang-tidy reads the newest GCC's headers installed, which may be too new for it.
GCC_DIR ?= $(dir $(shell g++ -print-libgcc-file-name 2>/dev/null))

.PHONY: all configure build test format format-check lint fuzz equiv sim corpus neorv32 \
	picorv32 neorv32-verilog ibex ibex-vhdl clean

all: build

configure:
	cmake -S . -B $(BUILD_DIR) -G $(GENERATOR) $(CMAKE_FLAGS)

build: configure
	cmake --build $(BUILD_DIR) -j $(JOBS)

test: build
	ctest --test-dir $(BUILD_DIR) --output-on-failure

format:
	find src tests \( -name '*.cpp' -o -name '*.hpp' \) -exec $(CLANG_FORMAT) -i {} +

format-check:
	find src tests \( -name '*.cpp' -o -name '*.hpp' \) -exec $(CLANG_FORMAT) --dry-run --Werror {} +

lint: configure
	find src -name '*.cpp' -exec $(CLANG_TIDY) -p $(BUILD_DIR) \
		--extra-arg=--gcc-install-dir=$(GCC_DIR) {} +

fuzz:
	CC=clang CXX=clang++ cmake -S . -B $(FUZZ_DIR) -G $(GENERATOR) -DCMAKE_BUILD_TYPE=Debug
	cmake --build $(FUZZ_DIR) --target fuzz_vhdl_parser fuzz_verilog_converter \
		fuzz_systemverilog -j $(JOBS)
	mkdir -p $(FUZZ_DIR)/corpus $(FUZZ_DIR)/corpus_v $(FUZZ_DIR)/corpus_sv
	i=0; for f in tests/equiv/cases_sv/*/design.sv; do \
		i=$$((i + 1)); cp $$f $(FUZZ_DIR)/corpus_sv/seed$$i.sv; done
	cp -n tests/vhdl/corpus/*.vhd $(FUZZ_DIR)/corpus/
	i=0; for f in tests/equiv/cases_v/*/design*.v tests/sim/cases/*.v; do \
		i=$$((i + 1)); cp $$f $(FUZZ_DIR)/corpus_v/seed$$i.v; done
	$(FUZZ_DIR)/tests/vhdl/fuzz_vhdl_parser $(FUZZ_DIR)/corpus -max_total_time=$(FUZZ_TIME)
	$(FUZZ_DIR)/tests/verilog/fuzz_verilog_converter $(FUZZ_DIR)/corpus_v \
		-max_total_time=$(FUZZ_TIME) -rss_limit_mb=2048
	$(FUZZ_DIR)/tests/verilog/fuzz_systemverilog $(FUZZ_DIR)/corpus_sv \
		-max_total_time=$(FUZZ_TIME) -rss_limit_mb=2048

# Cross-tool formal equivalence check (docs/PLAN.md section 8): needs
# ghdl, yosys and eqy on PATH (e.g. from oss-cad-suite), so this is not
# part of `test`.
equiv: build
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge --opt clocked-process=split
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge --to verilog
	python3 tests/equiv/run_equiv.py $(BUILD_DIR)/src/driver/hdlbridge --to verilog \
		--opt clocked-process=split
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge --std93
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge --to sv
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge --to verilog
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge --to verilog \
		--cases-dir tests/equiv/cases_sv
	python3 tests/equiv/run_equiv_v.py $(BUILD_DIR)/src/driver/hdlbridge \
		--cases-dir tests/equiv/cases_sv

# Verilog and its VHDL simulated side by side (iverilog, ghdl): tests, not proofs.
sim: build
	python3 tests/sim/run_sim.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/sim/run_sim_vhdl.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --std93
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --procedural
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --procedural --std93
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --procedural --to sv
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --procedural --to verilog
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --to sv
	python3 tests/sim/run_random.py $(BUILD_DIR)/src/driver/hdlbridge --to verilog

# Corpus statistics (docs/PLAN.md section 1), informational only, not a
# pass/fail gate like `test` -- see run_corpus.py's own doc comment.
corpus: build
	python3 tests/corpus/run_corpus.py $(BUILD_DIR)/src/driver/hdlbridge

# The cores the converter is tried on, pinned as submodules and fetched when first needed.
NEORV32 ?= submodules/neorv32
PICORV32 ?= submodules/picorv32
IBEX ?= submodules/ibex

submodules/%/README.md:
	git submodule update --init --depth 1 submodules/$*

# NEORV32 whole core: convert, elaborate and compare with the VHDL (docs/NEORV32_GAPS.md).
# Slow. Another checkout of the pinned commit: `make neorv32 NEORV32=~/neorv32`.
neorv32: build $(NEORV32)/README.md
	python3 tests/neorv32/run_neorv32.py $(BUILD_DIR)/src/driver/hdlbridge $(NEORV32)

# The same for the Verilog output, read by Yosys's own parser; one job, so little memory.
neorv32-verilog: build $(NEORV32)/README.md
	python3 tests/neorv32/run_neorv32.py $(BUILD_DIR)/src/driver/hdlbridge $(NEORV32) \
		--to verilog --jobs 1 --memory 3

# PicoRV32: convert, prove each module and run a program on both cores. Slow.
picorv32: build $(PICORV32)/README.md
	python3 tests/picorv32/run_picorv32.py $(BUILD_DIR)/src/driver/hdlbridge $(PICORV32)
	python3 tests/picorv32/run_picorv32.py $(BUILD_DIR)/src/driver/hdlbridge $(PICORV32) \
		--to sv

# Ibex to Verilog, proven module by module (hours; one solver at a time, capped in memory).
ibex: build submodules/ibex/README.md
	python3 tests/ibex/run_ibex.py $(BUILD_DIR)/src/driver/hdlbridge --ibex $(IBEX)

# The same for the VHDL output, which GHDL reads.
ibex-vhdl: build submodules/ibex/README.md
	python3 tests/ibex/run_ibex.py $(BUILD_DIR)/src/driver/hdlbridge --ibex $(IBEX) --to vhdl

clean:
	rm -rf $(BUILD_DIR) $(FUZZ_DIR)
