#include "JIT.h"

//Different Archs.
#include "Assemblyx64.h"
#include "AssemblyAARCH32.h"
#include "AssemblyAARCH64.h"
#include "AssemblyThumb2.h"
#include "AssemblyThumb1.h"

extern uint8_t _wendigoMainGlobalInputArch;

//Points the assembler at the output buffers and installs the selected backend.
uint8_t initAssembler(WILDescriptor* WILDetails)
{
	_wendigoAssemblerTextBuffer = WILDetails->WILTEXTOutputBuffer;
	_wendigoAssemblerTextBufferMaxLength = *WILDetails->WILTEXTOutputBufferSize;
	_wendigoAssemblerTextBufferLength = 0;

	_wendigoAssemblerBSSBuffer = WILDetails->WILBSSOutputBuffer;
	_wendigoAssemblerBSSBufferMaxLength = WILDetails->WILBSSOutputBufferSize ? *WILDetails->WILBSSOutputBufferSize : 0;
	_wendigoAssemblerBSSBufferLength = 0;

	_wendigoAssemblerDATABuffer = WILDetails->WILDATAOutputBuffer;
	_wendigoAssemblerDATABufferMaxLength = WILDetails->WILDATAOutputBufferSize ? *WILDetails->WILDATAOutputBufferSize : 0;
	_wendigoAssemblerDATABufferLength = 0;

	_wendigoAssemblerRODATABuffer = WILDetails->WILRODATAOutputBuffer;
	_wendigoAssemblerRODATABufferMaxLength = WILDetails->WILRODATAOutputBufferSize ? *WILDetails->WILRODATAOutputBufferSize : 0;
	_wendigoAssemblerRODATABufferLength = 0;

	switch(_wendigoMainGlobalInputArch)
	{
		case ARCH_X64:		return x64Initialise();
		case ARCH_X86:		return x86Initialise();
		case ARCH_AARCH64:	return AARCH64Initialise();
		case ARCH_AARCH32:	return AARCH32Initialise();
		case ARCH_THUMB2:	return Thumb2Initialise();
		case ARCH_THUMB:	return Thumb1Initialise();
	}

	return 1;
}
