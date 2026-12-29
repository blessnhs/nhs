/* edu_app.c - uses the driver edu.c:  tcc edu_app.c -o edu_app.exe */
#include <windows.h>
#include <stdio.h>
#include <jgos.h>

int main( void )
{
    for( unsigned n = 1 ; n <= 10 ; n++ )
    {
        unsigned answer = 0, length = 0;
        int status = JG_DriverCall( "edu", 1, &n, sizeof( n ), &answer, sizeof( answer ), &length );
        if( status < 0 ) { printf( "the driver says %08x\n", status ); return 1; }
        printf( "%u! = %u\n", n, answer );
    }
    return 0;
}
