#include "JIT.h"

//Different Archs.
#include "Assemblyx64.h"
#include "AssemblyAARCH32.h"
#include "AssemblyThumb2.h"

extern uint8_t _wendigoMainGlobalInputArch;

void initJIT(void)
{
	//Allocating for Assembler. (Just for now lol)
	_wendigoAssemblerTextBuffer = calloc(4, 1024);
	if (!_wendigoAssemblerTextBuffer) return;

	_wendigoAssemblerTextBufferLength = 0;

	//Directing assembler functions to correct architecture.
	switch(_wendigoMainGlobalInputArch)
	{
		case ARCH_X64:
		{
			assemblerMove = x64JITMove;

			assemblerAdd = x64JITAdd;
			assemblerSub = x64JITSub;
			assemblerMul = x64JITMul;
			assemblerDiv = x64JITDiv;
			assemblerMod = x64JITMod;

			assemblerOR = x64JITOR;
			assemblerXOR = x64JITXOR;
			assemblerAND = x64JITAND;
			assemblerNOT = x64JITNOT;

			assemblerSHL = x64JITSHL;
			assemblerSHR = x64JITSHR;

			assemblerReference = x64JITReference;
			assemblerDereference = x64JITDereference;

			assemblerPush = x64JITPush;
			assemblerPop = x64JITPop;

			assemblerCall = x64JITCall;
			assemblerReturn = x64JITReturn;

			assemblerCMP = x64JITCMP;

			assemblerEQ = x64JITJEQ;
			assemblerNE = x64JITJNE;

			assemblerLT = x64JITJLT;
			assemblerGT = x64JITJGT;
			return;
		}

		case ARCH_AARCH32: 
		{
			assemblerMove = AARCH32JITMove;

			assemblerAdd = AARCH32JITAdd;
			assemblerSub = AARCH32JITSub;
			assemblerMul = AARCH32JITMul;
			assemblerDiv = AARCH32JITDiv;
			assemblerMod = AARCH32JITMod;

			assemblerOR = AARCH32JITOR;
			assemblerXOR = AARCH32JITXOR;
			assemblerAND = AARCH32JITAND;
			assemblerNOT = AARCH32JITNOT;

			assemblerSHL = AARCH32JITSHL;
			assemblerSHR = AARCH32JITSHR;

			assemblerPush = AARCH32JITPush;
			assemblerPop = AARCH32JITPop;

			assemblerCall = AARCH32JITCall;
			assemblerReturn = AARCH32JITReturn;

			assemblerCMP = AARCH32JITCMP;

			assemblerEQ = AARCH32JITJEQ;
			assemblerNE = AARCH32JITJNE;

			assemblerLT = AARCH32JITJLT;
			assemblerGT = AARCH32JITJGT;
			return;
		}

		case ARCH_THUMB2:
		{
			assemblerMove = Thumb2JITMove;

			assemblerAdd = Thumb2JITAdd;
			assemblerSub = Thumb2JITSub;
			assemblerMul = Thumb2JITMul;
			assemblerDiv = Thumb2JITDiv;
			assemblerMod = Thumb2JITMod;

			assemblerOR = Thumb2JITOR;
			assemblerXOR = Thumb2JITXOR;
			assemblerAND = Thumb2JITAND;
			assemblerNOT = Thumb2JITNOT;

			assemblerSHL = Thumb2JITSHL;
			assemblerSHR = Thumb2JITSHR;

			assemblerReference = Thumb2JITReference;
			assemblerDereference = Thumb2JITDereference;

			assemblerPush = Thumb2JITPush;
			assemblerPop = Thumb2JITPop;

			assemblerCall = Thumb2JITCall;
			assemblerReturn = Thumb2JITReturn;

			assemblerCMP = Thumb2JITCMP;

			assemblerEQ = Thumb2JITJEQ;
			assemblerNE = Thumb2JITJNE;

			assemblerLT = Thumb2JITJLT;
			assemblerGT = Thumb2JITJGT;
			return;
		}

	}

	return;
}
