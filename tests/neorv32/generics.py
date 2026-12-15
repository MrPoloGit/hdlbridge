# generics.py - parameter values for NEORV32 modules that have no default, or whose default
# builds nothing. SPDX-License-Identifier: Apache-2.0


def bits(value: str) -> tuple[str, str]:
    return ("bits", value)


GENERICS = {
    "bus_gateway": {"A_EN": True, "A_BASE": bits("00000000000000000000000000000000"),
        "A_SIZE": 16384, "A_TMO": 8, "B_EN": True,
        "B_BASE": bits("00000000000000000000000000000000"), "B_SIZE": 16384, "B_TMO": 8,
        "C_EN": True, "C_BASE": bits("00000000000000000000000000000000"), "C_SIZE": 16384,
        "C_TMO": 8, "D_EN": True, "D_BASE": bits("00000000000000000000000000000000"),
        "D_SIZE": 16384, "D_TMO": 8, "X_EN": True, "X_TMO": 8},
    "bus_io_switch": {"DEV_SIZE": 65536},
    "cache": {"NUM_BLOCKS": 4, "BLOCK_SIZE": 16, "UC_BEGIN": bits("1111"), "READ_ONLY": False,
        "BURSTS_EN": True},
    "cache_ram": {"TAG_WIDTH": 24, "IDX_WIDTH": 4, "OFS_WIDTH": 2},
    "clint": {"NUM_HARTS": 2},
    "cpu_alu": {"RISCV_ISA_M": True, "RISCV_ISA_Zba": True, "RISCV_ISA_Zbb": True,
        "RISCV_ISA_Zbc": True, "RISCV_ISA_Zbkb": True, "RISCV_ISA_Zbkc": True,
        "RISCV_ISA_Zbkx": True, "RISCV_ISA_Zbs": True, "RISCV_ISA_Zfinx": True,
        "RISCV_ISA_Zibi": True, "RISCV_ISA_Zicond": True, "RISCV_ISA_Zknd": True,
        "RISCV_ISA_Zkne": True, "RISCV_ISA_Zknh": True, "RISCV_ISA_Zksed": True,
        "RISCV_ISA_Zksh": True, "RISCV_ISA_Zmmul": True, "RISCV_ISA_Xcfu": True,
        "FAST_MUL_EN": True, "FAST_MUL_REGS": 1, "FAST_SHIFT_EN": True},
    "cpu_alu_bitmanip": {"FAST_SHIFT": True, "ZBA": True, "ZBB": True, "ZBC": True, "ZBKB": True,
        "ZBKC": True, "ZBKX": True, "ZBS": True},
    "cpu_alu_crypto": {"EN_ZKND": True, "EN_ZKNE": True, "EN_ZKNH": True, "EN_ZKSED": True,
        "EN_ZKSH": True},
    "cpu_alu_muldiv": {"FAST_MUL_EN": False, "FAST_MUL_REGS": 1, "DIVISION_EN": True},
    "cpu_alu_shifter": {"FAST_SHIFT_EN": False},
    "cpu_control": {"RISCV_ISA_A": True, "RISCV_ISA_B": True, "RISCV_ISA_C": True,
        "RISCV_ISA_M": True, "RISCV_ISA_U": True, "RISCV_ISA_Zaamo": True, "RISCV_ISA_Zalrsc": True,
        "RISCV_ISA_Zba": True, "RISCV_ISA_Zbb": True, "RISCV_ISA_Zbc": True, "RISCV_ISA_Zbkb": True,
        "RISCV_ISA_Zbkc": True, "RISCV_ISA_Zbkx": True, "RISCV_ISA_Zbs": True,
        "RISCV_ISA_Zcb": True, "RISCV_ISA_Zcmop": True, "RISCV_ISA_Zfinx": True,
        "RISCV_ISA_Zibi": True, "RISCV_ISA_Zicntr": True, "RISCV_ISA_Zicond": True,
        "RISCV_ISA_Zihpm": True, "RISCV_ISA_Zimop": True, "RISCV_ISA_Zkn": True,
        "RISCV_ISA_Zknd": True, "RISCV_ISA_Zkne": True, "RISCV_ISA_Zknh": True,
        "RISCV_ISA_Zks": True, "RISCV_ISA_Zksed": True, "RISCV_ISA_Zksh": True,
        "RISCV_ISA_Zkt": True, "RISCV_ISA_Zmmul": True, "RISCV_ISA_Sdext": True,
        "RISCV_ISA_Sdtrig": True, "RISCV_ISA_Smcntrpmf": True, "RISCV_ISA_Smpmp": True,
        "RISCV_ISA_Xcfu": True, "RISCV_ISA_E": False, "CPU_CONSTT_BR_EN": True, "HART_ID": 0,
        "VENDOR_ID": bits("00000000000000000000000000000000"),
        "BOOT_ADDR": bits("00000000000000000000000000000000"),
        "DEBUG_PARK_ADDR": bits("11111111111111111111111100000000"),
        "DEBUG_EXC_ADDR": bits("11111111111111111111111100000100")},
    "cpu_counters": {"ZICNTR_EN": True, "ZIHPM_EN": True, "SMCNTRPMF_EN": True, "UMODE_EN": True,
        "HPM_NUM": 2, "HPM_WIDTH": 40},
    "cpu_decompressor": {"ZCB_EN": True, "ZCMOP_EN": True},
    "cpu_frontend": {"HART_ID": 0, "RISCV_C": True, "RISCV_ZCB": True, "RISCV_ZCMOP": True},
    "cpu_hwtrig": {"NUM_TRIGGERS": 4},
    "cpu_lsu": {"HART_ID": 0, "AMO_EN": True},
    "cpu_pmp": {"NUM_REGIONS": 2, "GRANULARITY": 4, "TOR_EN": True, "NAP_EN": True},
    "cpu_regfile": {"AWIDTH": 4, "DWIDTH": 8, "ARCHSEL": 0, "RS3_EN": True, "R0_ZERO": True},
    "cpu_trace_simlog": {"LOG_FILE": ("text", "trace.log")},
    "debug_dm": {"NUM_HARTS": 2, "AUTHENTICATOR": True},
    "debug_dtm": {"IDCODE_VERSION": bits("0001"), "IDCODE_PARTID": bits("0000000000000000"),
        "IDCODE_MANID": bits("00000000000")},
    "dmem": {"AWIDTH": 4, "OUTREG": True},
    "gpio": {"GPIO_NUM": 8, "GPIO_DIR": True},
    "gptmr": {"NUM_SLICES": 2},
    "imem": {"AWIDTH": 4, "INITROM": False, "OUTREG": True},
    "imem_rom": {"AWIDTH": 12, "OUTREG": True},
    "neoTRNG": {"NUM_CELLS": 3, "NUM_INV_START": 5, "NUM_RAW_BITS": 8, "SIM_MODE": True},
    "neoTRNG_cell": {"NUM_INV": 5, "SIM_MODE": True},
    "neoled": {"FIFO_DEPTH": 2},
    "onewire": {"ONEWIRE_FIFO": 2},
    "prim_cnt": {"CWIDTH": 8},
    "prim_fifo": {"AWIDTH": 2, "DWIDTH": 4, "OUTGATE": True, "ASYNCRD": False},
    "prim_mul": {"DWIDTH": 8},
    "prim_spram": {"AWIDTH": 3, "DWIDTH": 4, "OUTREG": True},
    "pwm": {"NUM_CHANNELS": 2},
    "sdi": {"FIFO_DEPTH": 2},
    "slink": {"RX_FIFO_DEPTH": 2, "TX_FIFO_DEPTH": 2},
    "smc": {"BURST_EN": True, "BURST_SIZE": 8,
        "MEM_BASE": bits("11100000000000000000000000000000")},
    "spi": {"FIFO_DEPTH": 2},
    "sysinfo": {"INT_BOOTLOADER_EN": True, "IMEM_EN": True, "IMEM_ROM": True, "DMEM_EN": True,
        "ICACHE_EN": True, "DCACHE_EN": True, "CACHE_BURSTS_EN": True, "SMC_EN": True,
        "XBUS_EN": True, "OCD_EN": True, "OCD_AUTH": True, "IO_GPIO_EN": True, "IO_CLINT_EN": True,
        "IO_UART0_EN": True, "IO_UART1_EN": True, "IO_SPI_EN": True, "IO_SDI_EN": True,
        "IO_TWI_EN": True, "IO_TWD_EN": True, "IO_PWM_EN": True, "IO_WDT_EN": True,
        "IO_TRNG_EN": True, "IO_CFS_EN": True, "IO_NEOLED_EN": True, "IO_GPTMR_EN": True,
        "IO_ONEWIRE_EN": True, "IO_DMA_EN": True, "IO_SLINK_EN": True, "IO_TRACEBUF_EN": True,
        "BUS_TMO_INT": 16, "BUS_TMO_EXT": 64, "NUM_HARTS": 2, "CLOCK_FREQUENCY": 1000,
        "BOOT_MODE_SELECT": 1, "IMEM_SIZE": 1024, "DMEM_SIZE": 1024, "ICACHE_NUM_BLOCKS": 4,
        "DCACHE_NUM_BLOCKS": 4, "CACHE_BLOCK_SIZE": 64, "CACHE_UC_BASE": bits("1111")},
    "tracebuf": {"DUAL_CORE_EN": True, "TRACE_DEPTH": 4},
    "trng": {"TRNG_FIFO": 2, "NUM_RO": 3, "NUM_INV": 5, "NUM_RBIT": 8},
    "twd": {"TWD_RX_FIFO": 2, "TWD_TX_FIFO": 2},
    "twi": {"FIFO_DEPTH": 2},
    "uart": {"RX_FIFO_DEPTH": 2, "TX_FIFO_DEPTH": 2},
    "xbus": {"REGSTAGE_EN": True},
    # Wrappers and test setups. Small memories: the proof maps them to flip-flops.
    "test_setup_approm": {"IMEM_SIZE": 4096, "DMEM_SIZE": 1024},
    "test_setup_bootloader": {"IMEM_SIZE": 1024, "DMEM_SIZE": 1024},
    "test_setup_on_chip_debugger": {"IMEM_SIZE": 1024, "DMEM_SIZE": 1024},
    "litex_core_complex": {"CONFIG": 2, "DEBUG": False},
    "xbus2axi4_bridge": {"BURST_EN": True, "BURST_LEN": 32},
}

# 'module@variant' compares a module again in another configuration. ENABLE sets every boolean
# parameter it has (bar those that exclude each other), so that the optional hardware is built.
ENABLE = "*enable*"
CPU_SIZES = {"PMP_NUM_REGIONS": 4, "HPM_NUM_CNTS": 4, "HPM_CNT_WIDTH": 40, "NUM_HW_TRIGGERS": 4}
TOP_SIZES = {"OCD_NUM_HW_TRIGGERS": 4, "PMP_NUM_REGIONS": 4, "HPM_NUM_CNTS": 4, "IO_GPIO_NUM": 8,
             "IO_PWM_NUM": 4, "IO_GPTMR_NUM": 2, "IO_UART0_RX_FIFO": 4, "IO_SPI_FIFO": 4}


def variant(module: str, **changes: object) -> dict:
    return {**GENERICS[module], **changes}


GENERICS |= {
    "cpu@full": {ENABLE: True, **CPU_SIZES},
    "core_complex@full": {ENABLE: True, **CPU_SIZES},
    # GHDL can't synthesize the random generator's latches, so it stays out.
    "top@full": {ENABLE: True, **TOP_SIZES, "IO_TRNG_EN": False},
    "cpu_regfile@arch1": variant("cpu_regfile", ARCHSEL=1),
    "cpu_regfile@arch2": variant("cpu_regfile", ARCHSEL=2),
    "cpu_regfile@arch3": variant("cpu_regfile", ARCHSEL=3),
    "cpu_alu_bitmanip@serial": variant("cpu_alu_bitmanip", FAST_SHIFT=False),
    "cpu_alu_shifter@barrel": variant("cpu_alu_shifter", FAST_SHIFT_EN=True),
    "cpu_alu_muldiv@multiplier": variant("cpu_alu_muldiv", FAST_MUL_EN=True),
    "prim_fifo@single": variant("prim_fifo", AWIDTH=0),
    "prim_fifo@async": variant("prim_fifo", ASYNCRD=True),
    "cache@read_only": variant("cache", READ_ONLY=True),
    "gpio@inputs": variant("gpio", GPIO_DIR=False),
    "imem@rom": variant("imem", AWIDTH=12, INITROM=True),
    "xbus2axi4_bridge@single": variant("xbus2axi4_bridge", BURST_EN=False),
    **{f"litex_core_complex@{n}": variant("litex_core_complex", CONFIG=n, DEBUG=True)
       for n in (0, 1, 3, 4)},
}
