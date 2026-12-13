#include "Includes.h"

//WIL Header.
typedef struct _WILHeader
{
    int32_t WILSignature;
    int32_t WILProperties;

    int32_t WILFlags;
    int32_t WILEntryPoint;
    
    int32_t WILTableCount;
    int32_t* WILTableOffsets;    
} WILHeader;

int8_t parseWILFormat(WILHeader* Header, int8_t* Buffer, uint32_t Size);

//String Content.
typedef struct _StringIdentifier
{
    uint16_t    NameLength;
    int8_t*     Name;
} StringIdentifier;

uint32_t getStringTableLocation(WILHeader* Header, int8_t* Buffer, uint32_t Size);

int8_t initStringLookupTable(int8_t* LookupTableLocation, uint32_t LookupTableSize);
int8_t initStringTable(int8_t* StringTableLocation, uint32_t StringTableSize);

StringIdentifier* lookupStringTable(uint32_t FunctionSignature);

//High-level Datatype Lookup.
int8_t initDatatypeLookupTable(int8_t* Location, uint32_t Size);