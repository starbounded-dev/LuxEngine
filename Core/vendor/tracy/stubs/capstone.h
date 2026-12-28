// Stands in for Capstone when building Tracy's server library for the editor. Tracy only uses it to
// disassemble sampled machine code, which the timeline profiler does not show: cs_open fails, so
// nothing below is ever reached. Keeps a large dependency out of the engine.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef size_t csh;
enum cs_arch { CS_ARCH_ARM, CS_ARCH_AARCH64, CS_ARCH_X86 };
enum cs_mode { CS_MODE_ARM, CS_MODE_32, CS_MODE_64 };
enum cs_err { CS_ERR_OK, CS_ERR_ARCH };
enum cs_opt_type { CS_OPT_DETAIL };
enum { CS_OPT_ON = 3, CS_GRP_JUMP = 1, CS_GRP_CALL = 2 };
enum { X86_OP_IMM = 2, ARM_OP_IMM = 2, AARCH64_OP_IMM = 2 };

struct cs_operand
{
	int type;
	int64_t imm;
};
struct cs_operands
{
	uint8_t op_count;
	cs_operand operands[1];
};
struct cs_detail
{
	uint8_t groups[1];
	uint8_t groups_count;
	cs_operands x86, arm, aarch64;
};
struct cs_insn
{
	uint64_t address;
	cs_detail* detail;
};

inline cs_err cs_open(cs_arch, cs_mode, csh*) { return CS_ERR_ARCH; }
inline cs_err cs_option(csh, cs_opt_type, size_t) { return CS_ERR_ARCH; }
inline size_t cs_disasm(csh, const uint8_t*, size_t, uint64_t, size_t, cs_insn**) { return 0; }
inline void cs_free(cs_insn*, size_t) {}
inline cs_err cs_close(csh*) { return CS_ERR_OK; }
