#pragma once
#include "Assembler.h"

/*
	VFP (ARM floating-point) instruction encodings, shared by the AArch32 and Thumb-2
	backends. The words are the A32 forms with condition AL (0xE); a Thumb-2 backend writes
	the same word as two halfwords, high halfword first.

	Registers are given as s-register numbers: a double uses d(n / 2).
		FPU_PRIMARY -> s0 / d0, FPU_SECONDARY -> s2 / d1, FARGUMENT_n -> s n / d(n / 2)

	Comparisons: VCMP + VMRS copy the FP flags to APSR. For unordered operands N=0 Z=0 C=1
	V=1, so MI (less), LS (less or equal), GT, GE and EQ are false, and NE is true.
*/

#define VFP_DOUBLE			(1u << 8)

#define VFP_VADD			0xEE300A00u
#define VFP_VSUB			0xEE300A40u
#define VFP_VMUL			0xEE200A00u
#define VFP_VDIV			0xEE800A00u
#define VFP_VNEG			0xEEB10A40u
#define VFP_VCMP			0xEEB40A40u
#define VFP_VMRS			0xEEF1FA10u		//VMRS APSR_nzcv, FPSCR
#define VFP_VMOV_REGISTER	0xEEB00A40u		//VMOV.F32/F64 Vd, Vm
#define VFP_VMOV_TO_SINGLE	0xEE000A10u		//VMOV Sn, Rt
#define VFP_VMOV_TO_CORE	0xEE100A10u		//VMOV Rt, Sn
#define VFP_VMOV_D0_R0_R1	0xEC410B10u		//VMOV d0, r0, r1
#define VFP_VCVT_PRECISION	0xEEB70AC0u		//F64 <-> F32 (sz = source is double)
#define VFP_VCVT_FROM_INT	0xEEB80A40u		//| (1 << 7) for a signed source
#define VFP_VCVT_TO_UINT	0xEEBC0AC0u		//round toward zero
#define VFP_VCVT_TO_SINT	0xEEBD0AC0u
#define VFP_VLDR			0xED100A00u		//| (1 << 23): positive offset
#define VFP_VSTR			0xED000A00u

#define VFP_CONDITION_EQ	0x0
#define VFP_CONDITION_NE	0x1
#define VFP_CONDITION_MI	0x4
#define VFP_CONDITION_LS	0x9
#define VFP_CONDITION_GE	0xA
#define VFP_CONDITION_GT	0xC

static inline uint8_t vfpRegister(uint8_t Register)
{
	switch (Register)
	{
		case REGISTER_FPU_PRIMARY:		return 0;
		case REGISTER_FPU_SECONDARY:	return 2;
	}

	if (Register >= REGISTER_FARGUMENT_0 && Register < REGISTER_FARGUMENT_0 + 16) return Register - REGISTER_FARGUMENT_0;
	return 0xFF;
}

//Field encoders. Single n: (n >> 1, n & 1); double d(n / 2): (d & 15, d >> 4).
static inline uint32_t vfpD(uint8_t Register, uint8_t isDouble)
{
	if (isDouble) { uint8_t D = Register >> 1; return ((uint32_t)(D & 15) << 12) | ((uint32_t)(D >> 4) << 22); }
	return ((uint32_t)(Register >> 1) << 12) | ((uint32_t)(Register & 1) << 22);
}

static inline uint32_t vfpN(uint8_t Register, uint8_t isDouble)
{
	if (isDouble) { uint8_t D = Register >> 1; return ((uint32_t)(D & 15) << 16) | ((uint32_t)(D >> 4) << 7); }
	return ((uint32_t)(Register >> 1) << 16) | ((uint32_t)(Register & 1) << 7);
}

static inline uint32_t vfpM(uint8_t Register, uint8_t isDouble)
{
	if (isDouble) { uint8_t D = Register >> 1; return (uint32_t)(D & 15) | ((uint32_t)(D >> 4) << 5); }
	return (uint32_t)(Register >> 1) | ((uint32_t)(Register & 1) << 5);
}

static inline uint32_t vfpSize(uint8_t isDouble)
{
	return isDouble ? VFP_DOUBLE : 0;
}

//Vd = Vn (op) Vm
static inline uint32_t vfpArithmetic(uint32_t Opcode, uint8_t isDouble, uint8_t D, uint8_t N, uint8_t M)
{
	return Opcode | vfpSize(isDouble) | vfpD(D, isDouble) | vfpN(N, isDouble) | vfpM(M, isDouble);
}

//VLDR/VSTR Vd, [Rn, #Offset] (Offset: multiple of 4, up to 1020)
static inline uint32_t vfpMemory(uint32_t Opcode, uint8_t isDouble, uint8_t Register, uint8_t Base, uint32_t Offset)
{
	return Opcode | (1u << 23) | vfpSize(isDouble) | vfpD(Register, isDouble) | ((uint32_t)Base << 16) | (Offset >> 2);
}

static inline uint8_t vfpCondition(uint8_t Condition)
{
	switch (Condition)
	{
		case CONDITION_EQUAL:		return VFP_CONDITION_EQ;
		case CONDITION_NOTEQUAL:	return VFP_CONDITION_NE;
		case CONDITION_LESS:		return VFP_CONDITION_MI;
		case CONDITION_LESSEQ:		return VFP_CONDITION_LS;
		case CONDITION_GREATER:		return VFP_CONDITION_GT;
		case CONDITION_GREATEREQ:	return VFP_CONDITION_GE;
	}

	return 0xFF;
}
