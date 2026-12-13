#include "Includes.h"

extern uint8_t _wendigoMainGlobalInputArch;
extern uint32_t _wendigoGlobalJump;

extern uint8_t _wendigoMainGlobalEndianFlag;
extern uint8_t _wendigoMainGlobalJITFlag;
extern uint8_t _wendigoGlobalExperimentalFlag;
extern uint8_t _wendigoKeepStackAligned;

uint8_t _wendigoGenerateAssembly(WILDescriptor* WILDetails, AllocatorDescriptor* AllocationDetails);

//Which fields follow each opcode, in order: signature (u32), type (u32), then a u16
//length and that many payload bytes.
enum StatementFields
{
    FIELD_SIGNATURE = 0x01,
    FIELD_TYPE      = 0x02,
    FIELD_PAYLOAD   = 0x04,
    FIELD_INVALID   = 0x80,
};

uint8_t wilStatementFields(uint8_t Opcode);