# program.py - a small RV32IM program that exercises the core's datapath, as machine words.
# SPDX-License-Identifier: Apache-2.0
from __future__ import annotations

DATA = 512  # where the program keeps its data, past its own code


def r_type(funct7: int, rs2: int, rs1: int, funct3: int, rd: int) -> int:
    return funct7 << 25 | rs2 << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | 0x33


def i_type(imm: int, rs1: int, funct3: int, rd: int, opcode: int = 0x13) -> int:
    return (imm & 0xFFF) << 20 | rs1 << 15 | funct3 << 12 | rd << 7 | opcode


def load(funct3: int, rd: int, imm: int, rs1: int) -> int:
    return i_type(imm, rs1, funct3, rd, 0x03)


def store(funct3: int, rs2: int, imm: int, rs1: int) -> int:
    return ((imm >> 5 & 0x7F) << 25 | rs2 << 20 | rs1 << 15 | funct3 << 12 | (imm & 0x1F) << 7
            | 0x23)


def branch(funct3: int, rs1: int, rs2: int, offset: int) -> int:
    return ((offset >> 12 & 1) << 31 | (offset >> 5 & 0x3F) << 25 | rs2 << 20 | rs1 << 15
            | funct3 << 12 | (offset >> 1 & 0xF) << 8 | (offset >> 11 & 1) << 7 | 0x63)


def words(with_multiply: bool) -> list[int]:
    start = [
        i_type(DATA, 0, 0, 1),     # x1 = data address
        i_type(0, 0, 0, 2),        # x2 = turn
        0x12345 << 12 | 3 << 7 | 0x37,  # lui x3
        i_type(0x678, 3, 0, 3),
    ]
    body = [
        r_type(0, 2, 3, 0, 4),     # add
        r_type(0x20, 2, 3, 0, 5),  # sub
        r_type(0, 5, 4, 4, 6),     # xor
        r_type(0, 5, 4, 7, 21),    # and
        r_type(0, 5, 4, 6, 22),    # or
        i_type(5, 4, 1, 7),        # slli
        i_type(3, 6, 5, 8),        # srli
        i_type(0x402, 5, 5, 9),    # srai
        r_type(0, 2, 3, 1, 10),    # sll
        r_type(0, 2, 6, 5, 23),    # srl
        r_type(0x20, 2, 6, 5, 24),  # sra
        r_type(0, 3, 5, 2, 11),    # slt
        r_type(0, 5, 3, 3, 12),    # sltu
        store(2, 4, 0, 1),
        store(2, 6, 4, 1),
        store(2, 3, 8, 1),
        store(0, 7, 8, 1),         # sb
        store(0, 9, 9, 1),
        store(1, 8, 10, 1),        # sh
        load(2, 13, 8, 1),
        load(0, 14, 9, 1),         # lb
        load(4, 15, 11, 1),        # lbu
        load(1, 16, 10, 1),        # lh
        load(5, 17, 8, 1),         # lhu
    ]
    for source in (7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 21, 22, 23, 24):
        body.append(r_type(0, source, 3, 4 if source % 2 else 0, 3))  # fold into x3
    if with_multiply:
        for funct3 in range(8):    # mul, mulh, mulhsu, mulhu, div, divu, rem, remu
            body.append(r_type(1, 6, 3, funct3, 25))
            body.append(store(2, 25, 16 + 4 * funct3, 1))
    body += [
        store(2, 3, 12, 1),
        i_type(0xC00, 0, 2, 26, 0x73),  # rdcycle: the two must take the same time
        store(2, 26, 48, 1),
        i_type(1, 2, 0, 2),
        i_type(6, 0, 0, 27),
    ]
    again = branch(1, 2, 27, -4 * len(body))  # bne back to the top of the loop
    end = [store(2, 3, 52, 1), 0x00100073]    # ebreak: the core traps and stops
    return start + body + [again] + end
