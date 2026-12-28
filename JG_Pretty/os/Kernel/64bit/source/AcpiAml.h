/**
 *  파일 : AcpiAml.h
 *
 *  전체 기능 : AML 해석기의 값과 노드 종류, 함수 선언
 */
#ifndef __ACPIAML_H__
#define __ACPIAML_H__

#include "Types.h"

// A small interpreter for the ACPI machine language (AML), the program code that the firmware of a PC
// brings along to describe batteries, keys and sleep states. Not re-entrant: one task at a time.

// Types of a value
#define AML_NONE        0
#define AML_INT         1
#define AML_STR         2       // pb, dwLen without the 0 at the end
#define AML_BUF         3       // pb, dwLen
#define AML_PKG         4       // pstElement, dwLen
#define AML_REFVALUE    5       // reference to another value
#define AML_REFBYTE     6       // reference to a byte of a buffer
#define AML_REFNODE     7       // a name of the tree: device, field, method...

typedef struct tagAmlNode AMLNODE;
typedef struct tagAmlValue
{
    BYTE  bType;
    BYTE  bHeap;                // lives as long as the tree, not only during one call
    DWORD dwLen;
    QWORD qwInt;
    union
    {
        BYTE* pb;
        struct tagAmlValue* pstElement;
        struct tagAmlValue* pstRef;
        AMLNODE* pstNode;
    } u;
} AMLVALUE;

// Types of a node
#define AMLN_SCOPE      0
#define AMLN_DEVICE     1
#define AMLN_NAME       2
#define AMLN_METHOD     3
#define AMLN_REGION     4
#define AMLN_FIELD      5
#define AMLN_BUFFIELD   6
#define AMLN_MUTEX      7
#define AMLN_OTHER      8

typedef void ( *AML_NOTIFY )( AMLNODE* pstDevice, DWORD dwValue );

BOOL AML_LoadTable( const void* pvTable );                          // DSDT or SSDT with its header
AMLNODE* AML_Find( AMLNODE* pstScope, const char* pcPath );         // "\\_SB_.PCI0" or a name in pstScope only
BOOL AML_Evaluate( AMLNODE* pstNode, int iArgs, const QWORD* pqwArgs, AMLVALUE* pstResult ); // result: until the next call
BOOL AML_EvaluateInt( AMLNODE* pstScope, const char* pcName, QWORD* pqwResult );
BOOL AML_PackageInt( const AMLVALUE* pstPackage, DWORD dwIndex, QWORD* pqwResult );
AMLNODE* AML_NextDevice( AMLNODE* pstLast );                        // NULL = first. Goes through the whole tree
AMLNODE* AML_Parent( AMLNODE* pstNode );
int  AML_NodeType( AMLNODE* pstNode );
void AML_PathName( AMLNODE* pstNode, char* pcOut, int iCapacity );
BOOL AML_HasID( AMLNODE* pstDevice, const char* pcID );             // "PNP0C0A"
void AML_SetNotify( AML_NOTIFY pfNotify );
void AML_SetEC( WORD wData, WORD wCommand );
BOOL AML_ECTransfer( BYTE bCommand, int iAddress, int iWrite, BYTE* pbRead );   // -1 = without
BYTE AML_ECStatus( void );
const char* AML_LastError( void );

#endif /* __ACPIAML_H__ */
