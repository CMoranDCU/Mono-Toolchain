#include "WILParser.h"

/*
    TABLEIDENTIFIER: = (int8_t)0xF0
    TABLESIZE: = (uint16_t)
    ...
    
    TABLECONTENTSIZE: (uint32_t)
*/

enum TableIdentifiers
{
    STRING_TABLE_IDENTIFIER = (int8_t)0xA0,
    LOOKUP_TABLE_IDENTIFIER = (int8_t)0xA1,
};

typedef struct _StringLookupTable
{
    int8_t Identifier;
    uint16_t TableSize;

    uint16_t Properties;

    uint32_t ContentSize;
    uint32_t* Content;
} StringLookupTable;

typedef struct _StringTable
{
    int8_t Identifier;
    uint16_t TableSize;

    uint32_t ContentSize;
    int8_t* Content;
} StringTable;


//Declaration of Tables.
static StringLookupTable* LookupTable = {0};

static int8_t* StringBuffer = 0;
static uint32_t StringBufferSize = 0;

int8_t parseWILFormat(WILHeader* Header, int8_t *Buffer, uint32_t Size)
{
    if(!Buffer || !Size || (Size < sizeof(WILHeader))) return 1;

    Header = (WILHeader*)Buffer;
    
    //Do properly in the future
    //if(Header->WILSignature != "WIL\0") return 2;

    if(!Header->WILTableCount) return 3;
    return 0;
}

uint32_t getStringTableLocation(WILHeader* Header, int8_t* Buffer, uint32_t Size)
{
    for(uint32_t x = 0; x < Header->WILTableCount; x++)
    {
        int32_t Offset = (Header->WILTableOffsets[x]);

        //Found String Lookup Table.
        if(Buffer[Offset] == LOOKUP_TABLE_IDENTIFIER) return (uint32_t)Offset;
    }

    //Didn't find a String table.
    return 0;
}

int8_t initStringLookupTable(int8_t* Location, uint32_t Size)
{
    if(!Location || !Size) return 1;

    //Ensuring the Table Identifier 
    if(Location[0] != LOOKUP_TABLE_IDENTIFIER) return 2;

    StringLookupTable* Lookup = (StringLookupTable*)Location;
    if(!Lookup->ContentSize) return 3;
    if(!Lookup->Content) return 4;

    //Not divisible by Pointer size.
    if(Lookup->ContentSize % 4) return 5;
    LookupTable = Lookup;
    return 0;
}

int8_t initStringTable(int8_t *StringTableLocation, uint32_t StringTableSize)
{
    if(!StringTableLocation || !StringTableSize) return 1;

    if(StringTableLocation[0] != STRING_TABLE_IDENTIFIER) return 2;

    StringTable* String = (StringTable*)StringTableLocation;
    return 0;
}

StringIdentifier* lookupStringTable(uint32_t FunctionSignature)
{
    if(!StringBuffer || !StringBufferSize || !LookupTable) return NULL;

    uint32_t StringOffset = LookupTable->Content[FunctionSignature];
    if(StringOffset >= StringBufferSize) return NULL;

    StringIdentifier* String = (StringIdentifier*)StringBuffer[StringOffset];
    return 0;
}   