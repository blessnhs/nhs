/*
 * JPEG decoding engine for DCT-baseline
 *
 *      JPEGLS - Copyright(c) 2004 by Hajime Uchimura(nikutama@gmail.com)
 * 
 * history::
 * 2003/04/28 | added OSASK-GUI ( by H.Kawai ) 
 * 2003/05/12 | optimized DCT ( 20-bits fixed point, etc...) -> line 407-464 ( by I.Tak. )
 * 2009/11/21 | optimized to RGB565 ( by kkamagui )
 */
/**
 *  파일 : JPEG.c
 *
 *  전체 기능 : JPEG 풀기 (기본 방식, baseline DCT만): 바탕화면 그림을 읽는 데 쓴다
 *    원래는 Hajime Uchimura의 JPEGLS이고, MINT64 OS용으로 고친 것이다 (아래의 저작권 표시)
 *    차례: JPEGInit()이 머리말을 읽는다 → JPEGDecode()가 작은 네모(MCU)마다 허프만 → 역양자화 → 역 DCT → 색 바꾸기를 한다
 *
 *  이 파일을 쓰는 곳 : SystemCall.c, USB/usb_video.c, Window.c
 */
#include "JPEG.h"

// 지그재그 테이블 
int zigzag_table[]={
     0, 1, 8, 16,9, 2, 3,10,
    17,24,32,25,18,11, 4, 5,
    12,19,26,33,40,48,41,34,
    27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,
    29,22,15,23,30,37,44,51,
    58,59,52,45,38,31,39,46,
    53,60,61,54,47,55,62,63,
    0
};

// -------------------------- I/O ----------------------------

/**
 *  파일에서 1바이트 읽기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : unsigned char - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → get_byte()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → get_byte()
 *  호출하는 곳 : get_word(), get_bits(), jpeg_sof(), jpeg_dqt(), jpeg_dht(), jpeg_sos(), JPEGInit()
 */
unsigned char get_byte(JPEG *jpeg)
{
    unsigned char c;
    c = jpeg->data[ jpeg->data_index ];
    jpeg->data_index++;
    
    return c;
}
/**
 *  파일에서 2바이트 읽기 (빅 엔디언)
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 값
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_sof() → get_word()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_sof() → get_word()
 *  호출하는 곳 : jpeg_skip(), jpeg_sof(), jpeg_dri(), jpeg_dqt(), jpeg_dht(), jpeg_sos()
 *  호출하는 함수 : get_byte()
 */
int get_word(JPEG *jpeg)
{
    unsigned char h,l;
    h = get_byte(jpeg);
    l = get_byte(jpeg);
    // [비트] 먼저 온 바이트가 위 8비트다
    return (h<<8)|l;
}

/**
 *  압축된 데이터에서 비트를 꺼내기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *           bit (int) - 꺼낼 비트 수
 *  반환   : unsigned short - 값
 *           0xFF 뒤에 채워 넣은 0x00은 버린다
 *  콜스택 : 부트로더 → START → Main() → … → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_huff_decode() → get_bits()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_huff_decode() → get_bits()
 *  호출하는 곳 : jpeg_huff_decode(), jpeg_get_value()
 *  호출하는 함수 : get_byte()
 */
unsigned short get_bits(JPEG *jpeg,int bit)
{
    unsigned char  c;
    unsigned short ret;
    unsigned long  buff;
    int remain;
    
    buff   = jpeg->bit_buff;
    remain = jpeg->bit_remain;

    while(remain <= 16){
        c = get_byte(jpeg);
        if(c == 0xFF) {  // 마커 오류를 방지를 위해 FF - FF 00 는 제거
            get_byte(jpeg);
        }
        // [비트] 새 바이트를 아래에 이어 붙인다
        buff = (buff << 8) | c;
        remain += 8;
    }
    // [비트] 가장 먼저 들어온 비트들이 위에 있다. 남은 자리만큼 밀어 내리고 필요한 비트만 남긴다
    ret = (unsigned short)(buff>>(remain - bit))&((1<<bit)-1);
    remain -= bit;

    jpeg->bit_remain = remain;
    jpeg->bit_buff   = buff;
    
    return ret;
}

// ------------------------ JPEG 세그먼트 구현 -----------------

/**
 *  지원하지 않는 것은 버퍼에서 제외
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_skip()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_skip()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word()
 */
void jpeg_skip(JPEG *jpeg)
{
    unsigned w;
    w = get_word(jpeg) - 2;
    jpeg->data_index += w;
}

/**
 *  SOF: 그림의 크기와 색 성분(밝기, 색)의 정보 읽기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_sof()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_sof()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word(), get_byte()
 */
int jpeg_sof(JPEG *jpeg)
{
    unsigned char c,n;
    int i,h,v;
    
    c = get_word(jpeg);

    c = get_byte(jpeg); // bpp
    jpeg->height = get_word(jpeg);
    jpeg->width  = get_word(jpeg);

    n = get_byte(jpeg);    // Num of compo
    jpeg->compo_count = n; // nf
    
    for(i=0;i<n;i++){
        jpeg->compo_id[i] = get_byte(jpeg);

        c = get_byte(jpeg);
        jpeg->compo_sample[i] = c;
        // [비트] 위 4비트 = 가로 배수, 아래 4비트 = 세로 배수
        h = (c>>4) & 0x0F;
        v =  c     & 0x0F;

        if(jpeg->max_h < h)
            jpeg->max_h = h;
        if(jpeg->max_v < v)
            jpeg->max_v = v;
        
        // [비트] 위 4비트 = 가로 배수, 아래 4비트 = 세로 배수
        jpeg->compo_h[i] = (c>>4)&0x0F;
        jpeg->compo_v[i] = c & 0x0F;

        jpeg->compo_qt[i] = get_byte(jpeg);
    }
    return 0;
}

/**
 *  DRI: 몇 네모마다 처음부터 다시 시작하는지 읽기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_dri()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_dri()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word()
 */
void jpeg_dri(JPEG *jpeg)
{
    get_word(jpeg);
    jpeg->interval = get_word(jpeg);
}

/**
 *  DQT: 양자화 표(나눈 수) 읽기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_dqt()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_dqt()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word(), get_byte()
 */
int jpeg_dqt(JPEG *jpeg)
{
    unsigned char c;
    int i,j,v,size;
    
    size = get_word(jpeg) - 2;
    
    while(size>0) {
        
        c = get_byte(jpeg);
        size--;
        // [비트] 아래 3비트 = 표 번호
        j = c & 7;
        if(j > jpeg->n_dqt)
            jpeg->n_dqt = j;

        // [비트] 위 비트가 0이 아니면 2바이트짜리 표다. 위 8비트만 쓴다
        if((c>>3)){
            // 16 bit DQT
            for(i=0;i<64;i++){
                v = get_word(jpeg);
                size-=2;
                // [비트] 8비트 내린다 (256으로 나눈 몫)
                jpeg->dqt[j][ i ] = (v>>8);
            }
        }
        else{
            //  8 bit DQT
            for(i=0;i<64;i++){
                v = get_byte(jpeg);
                size--;
                jpeg->dqt[j][ i ] = v;
            }
        }
    }
    return 0;
}

/**
 *  DHT: 허프만 표 읽기 (길이마다의 글자 수로 코드를 만든다)
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_dht()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_dht()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word(), get_byte()
 */
int jpeg_dht(JPEG *jpeg)
{
    unsigned tc,th;
    unsigned code = 0;
    unsigned char val;
    int i,j,k,num,Li[17];
    int len;
    HUFF *table;
    
    len = get_word(jpeg) - 2;

    while(len > 0)
    {
        val = get_byte(jpeg);
        
        // [비트] 위 4비트 = 종류(0 DC, 1 AC), 아래 4비트 = 표 번호
        tc = (val>>4) & 0x0F; // 테이블 클래스(DC/AC 성분 선택)
        th =  val     & 0x0F; // 테이블 헤더(몇 번째 플레인인가?)

        table = (HUFF*)&(jpeg->huff[tc][th]);

        num = 0;
        for (i = 1; i <= 16; i++) {
            Li[i] = get_byte(jpeg);
            num += Li[i];
        }
        table->elem = num;

        // 코드 생성
        k=0;
        for(i=1;i<=16;i++) {
            for(j=0;j<Li[i];j++) {
                table->size[k++] = i;
            }
        }

        k=0;
        code=0;
        i = table->size[0];
        while(k<num) {
            while(table->size[k] == i){
                table->code[k++] = code++;
            }
            if(k>=num)
                break;
            do{
                // [비트] 코드의 길이가 한 비트 늘어나면 왼쪽으로 민다
                code = code << 1;
                i++;
            }while(table->size[k] != i);
        }
        
        for(k=0;k<num;k++)
            table->value[k] = get_byte(jpeg);

        len = len - 18 - num;
    }
    return 0;
}

/**
 *  SOS: 어느 성분이 어느 허프만 표를 쓰는지 읽기. 이 뒤부터 압축된 데이터다
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_sos()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_sos()
 *  호출하는 곳 : JPEGInit()
 *  호출하는 함수 : get_word(), get_byte()
 */
void jpeg_sos(JPEG *jpeg)
{
    int i;
    unsigned char c;
    get_word(jpeg);

    jpeg->scan_count = get_byte(jpeg);

    for(i=0;i<jpeg->scan_count;i++) {
        c = get_byte(jpeg);
        //printf(" id :%d\n",c);
        jpeg->scan_id[i] = c;

        c = get_byte(jpeg);
        // [비트] 위 4비트 = DC 표 번호, 아래 4비트 = AC 표 번호
        jpeg->scan_dc[i] = c >> 4;   // DC Huffman Table
        jpeg->scan_ac[i] = c & 0x0F; // AC Huffman Table
    }
    //3 bytes skip
    get_byte(jpeg);
    get_byte(jpeg);
    get_byte(jpeg);
}

void jpeg_idct_init(void);

/**
 *  JPEG 이미지 파일의 전체가 담긴 파일 버퍼와 크기를 이용해서 JPEG 자료구조를 초기화
 *
 *  기능   : 파일 버퍼의 내용을 분석하여 이미지 전체의 크기와 기타 정보를 JPEG 자료구조에 삽입
 *           머리말을 읽어 그림의 크기와 표들을 자료구조에 넣는다. 뒤이어 jpeg->width와 height만큼 메모리를 준비하고 JPEGDecode()를 부른다
 *  입력   : pbFileBuffer (BYTE*) - 파일 전체
 *           dwFileSize (DWORD) - 파일의 크기
 *  출력   : jpeg (JPEG*) - 채울 자료구조
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit()
 *  호출하는 곳 : ProcessSystemCall(), decode_mjpeg_frame(), DrawBackgroundImage()
 *  호출하는 함수 : jpeg_idct_init(), get_byte(), jpeg_sof(), jpeg_dht(), jpeg_dqt(), jpeg_dri(), jpeg_sos(), jpeg_skip()
 */
BOOL JPEGInit(JPEG *jpeg, BYTE* pbFileBuffer, DWORD dwFileSize)
{
    int i;
    unsigned char c;

    jpeg_idct_init();
    for(i=0;i<3;i++)
        jpeg->mcu_preDC[i]=0;
    jpeg->n_dqt = 0;

    jpeg->max_h = 0;
    jpeg->max_v = 0;
    jpeg->bit_remain = 0;
    jpeg->bit_buff   = 0;
    // DRI
    jpeg->interval = 0;
    
    // Data의 정보 설정
    jpeg->data_index = 0;
    jpeg->data_size = dwFileSize;
    jpeg->data = pbFileBuffer;
    
//    return 0;
//}
//
//int jpeg_header(JPEG *jpeg)
//{
//    unsigned char c;

    while(1)
    {
        if( jpeg->data_index > jpeg->data_size )
        {
            return FALSE;
        }
        c = get_byte(jpeg);

        if( jpeg->data_index > jpeg->data_size )
        {
            return FALSE;
        }
        c = get_byte(jpeg);

        switch(c)
        {
        case 0xD8:// printf("SOI\n");
            break;
        case 0xD9:// printf("EOI\n");
            return FALSE;
            break;
        case 0xC0:
            jpeg_sof(jpeg);
            break;
        case 0xC4:
            jpeg_dht(jpeg);
            break;
        case 0xDB:
            jpeg_dqt(jpeg);
            break;
        case 0xDD:
            jpeg_dri(jpeg);
            break;
        case 0xDA:
            jpeg_sos(jpeg);
            return TRUE;
        default:
            jpeg_skip(jpeg);
            break;
        }
    }
    return FALSE;
}

// MCU decode

/**
 *  풀기 준비: 성분마다의 배수와 표를 찾아 네모(MCU)의 크기를 정한다
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 0이면 성공
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_init()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_init()
 *  호출하는 곳 : JPEGDecode()
 */
int jpeg_decode_init(JPEG *jpeg)
{
    int i,j;

    for(i=0;i<jpeg->scan_count;i++) {
        // i:scan
        for(j=0;j<jpeg->compo_count;j++) {
            // j:frame
            if(jpeg->scan_id[i] ==jpeg->compo_id[j]){
                //printf("scan %d is frame %d\n",i,j);
                jpeg->scan_h[i] = jpeg->compo_h[j];
                jpeg->scan_v[i] = jpeg->compo_v[j];
                jpeg->scan_qt[i]= jpeg->compo_qt[j];
                break;
            }
        }
        if(j>=jpeg->compo_count){
            return 1;
        }
    }
    
    jpeg->mcu_width  = jpeg->max_h * 8;
    jpeg->mcu_height = jpeg->max_v * 8;
    
    for(i=0;i<32*32*4;i++){
        jpeg->mcu_buf[i] = 0x80;
    }
    for(i=0;i<jpeg->scan_count;i++){
        jpeg->mcu_yuv[i] = jpeg->mcu_buf + i*32*32;
    }
    return 0;
}

/**
 *  허프만 1 코드 디코딩
 *
 *  기능   : 한 비트씩 더 읽으며 표에 있는 코드와 비교한다
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *           tc (int) - 종류 (0 DC, 1 AC)
 *           th (int) - 표 번호
 *  반환   : int - 풀린 값, 없으면 음수
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_huff_decode()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_huff_decode()
 *  호출하는 곳 : jpeg_decode_huff()
 *  호출하는 함수 : get_bits()
 */
int jpeg_huff_decode(JPEG *jpeg,int tc,int th)
{
    HUFF *h = &(jpeg->huff[tc][th]);
    int code,size,k,v;
    code = 0;
    size = 0;
    k = 0;

    while( size < 16 ){
        size++;
        v = get_bits(jpeg,1);
        if(v < 0){
            return v;
        }
        // [비트] 한 비트를 더 읽어 코드의 끝에 붙인다
        code = (code << 1) | v;

        while(h->size[k] == size){
            if(h->code[k] == code){
                return h->value[k];
            }
            k++;
        }
    }

    return -1;
}

// 역 DCT
int base_img[64][64];

/**
 *  역 DCT에 쓸 기본 그림 64장을 미리 만들어 두기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGInit() → jpeg_idct_init()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGInit() → jpeg_idct_init()
 *  호출하는 곳 : JPEGInit()
 */
void jpeg_idct_init(void)
{
    int u, v, m, n;
    int tmpm[8], tmpn[8];
    int cost[32];
    cost[ 0] =  32768; cost[ 1] =  32138; cost[ 2] =  30274; cost[ 3] =  27246; cost[ 4] =  23170; cost[ 5] =  18205; cost[ 6] =  12540; cost[ 7] =   6393;
    cost[ 8] =      0; cost[ 9] =  -6393; cost[10] = -12540; cost[11] = -18205; cost[12] = -23170; cost[13] = -27246; cost[14] = -30274; cost[15] = -32138;
    for (u = 0; u < 16; u++)
        cost[u + 16] = - cost[u];

    for (u = 0; u < 8; u++) {
        {
            int i=u, d=u*2;
            if (d == 0)
                i = 4;
            for (m = 0; m < 8; m++){
                tmpm[m] = cost[i]; // 컬럼 Cos 값
                // [비트] 각도를 32로 나눈 나머지 (한 바퀴 = 32)
                i=(i+d)&31;
            }
        }
        for (v = 0; v < 8; v++) {
            {
                int i=v,d=v*2;
                if (d == 0)
                    i=4;
                for (n = 0; n < 8; n++){
                    tmpn[n] = cost[i]; // Row Cos 값
                    // [비트] 각도를 32로 나눈 나머지 (한 바퀴 = 32)
                    i=(i+d)&31;
                }
            }
            // 확장하여 기본 이미지 생성
            for (m = 0; m < 8; m++) {
                for (n = 0; n < 8; n++) {
                    // [비트] 고정 소수점(15비트)의 곱이라 15비트를 밀어 되돌린다
                    base_img[u * 8 + v][m * 8 + n] = (tmpm[m] * tmpn[n])>>15;
                }
            }
        }
    }
    return;
}

/**
 *  역 DCT: 계수마다 기본 그림을 곱해 더해 8x8 픽셀을 되살리기. 계수가 0이면 건너뛴다
 *
 *  입력   : block (int*) - 계수 64개
 *  출력   : dest (int*) - 픽셀 64개
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu() → jpeg_idct()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_idct()
 *  호출하는 곳 : jpeg_decode_mcu()
 */
void jpeg_idct(int *block, int *dest)
{
    int i, j ,k;

    for (i = 0; i < 64; i++)
        dest[i] = 0;

    for (i = 0; i < 64; i++) {
        k = block[i];
        if(k) { //k가 0인 경우는 제외
            for (j = 0; j < 64; j++) {
                dest[j] += k * base_img[i][j];
            }
        }
    }
    // 고정 소수점을 정수로 변환
    for (i = 0; i < 64; i++)
        // [비트] 고정 소수점(17비트)을 정수로 되돌린다
        dest[i] >>= 17;
    return;
}

/**
 *  정한 비트 수의 값 읽기 (가장 위 비트가 0이면 음수)
 *
 *  기능   : 디코딩된 숫자를 반환
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *           size (int) - 비트 수
 *  반환   : int - 값
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_get_value()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff() → jpeg_get_value()
 *  호출하는 곳 : jpeg_decode_huff()
 *  호출하는 함수 : get_bits()
 */
int jpeg_get_value(JPEG *jpeg,int size) {
    int val = 0;
    if(size == 0)
        val = 0;
    else
    {
        val = get_bits(jpeg,size);
        // [비트] 가장 위 비트가 0이면 음수다. 2의 거듭제곱을 빼서 되돌린다
        if (!(val & (1<<(size-1))))
            val = val - (1 << size) + 1;
    }
    return val;
}

/**
 *  8x8 네모 하나의 계수를 풀고, 양자화 표를 곱하고, 지그재그 순서를 되돌리기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *           scan (int) - 색 성분의 번호 (0 = 밝기, 1과 2 = 색)
 *  출력   : block (int*) - 계수 64개
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_decode_huff()
 *  호출하는 곳 : jpeg_decode_mcu()
 *  호출하는 함수 : jpeg_huff_decode(), jpeg_get_value()
 */
int jpeg_decode_huff(JPEG *jpeg,int scan,int *block)
{
    int size, val, run, index;
    int *pQt = (int *)(jpeg->dqt[jpeg->scan_qt[scan]]);
    
    // DC
    size = jpeg_huff_decode(jpeg,0,jpeg->scan_dc[scan]);
    if(size < 0)
        return 0;
    val = jpeg_get_value(jpeg,size);
    jpeg->mcu_preDC[scan] += val;
    block[0] = jpeg->mcu_preDC[scan] * pQt[0];

    //AC 디코딩
    index = 1;
    while(index<64)
    {
        size = jpeg_huff_decode(jpeg,1,jpeg->scan_ac[scan]);
        if(size < 0)
            break;
        // EOB
        if(size == 0)
            break;
        
        // RLE
        // [비트] 위 4비트 = 건너뛸 0의 수, 아래 4비트 = 이어지는 값의 비트 수
        run  = (size>>4)&0xF;
        size = size & 0x0F;
        
        val = jpeg_get_value(jpeg,size);
        if(val>=0x10000) {
            // 마커 발견
            return val;
        }

        // ZRL
        while (run-- > 0)
            block[ zigzag_table[index++] ] = 0;
        
        block[ zigzag_table[index] ] = val * pQt[index];
        index++;
    }
    while(index<64)
        block[zigzag_table[index++]]=0;
    return 0;
}

/**
 *  8x8 네모를 성분의 배수에 맞춰 늘려 붙이기
 *
 *  입력   : src (int*) - 8x8 픽셀
 *           width (int) - dest의 가로 크기
 *           x0 (int) - 왼쪽
 *           y0 (int) - 위쪽
 *           x1 (int) - 오른쪽
 *           y1 (int) - 아래쪽
 *  출력   : dest (int*) - 붙일 곳
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu() → jpeg_mcu_bitblt()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu() → jpeg_mcu_bitblt()
 *  호출하는 곳 : jpeg_decode_mcu()
 */
void jpeg_mcu_bitblt(int *src,int *dest,int width,
                     int x0,int y0,int x1,int y1)
{
    int w,h;
    int x,y,x2,y2;
    w = x1 - x0;
    h = y1 - y0;
    
    for(y=y0;y<y1;y++) {
        y2 = (y-y0) * 8 / h;
        
        for(x=x0;x<x1;x++) {
            x2 = (x-x0) * 8 / w;
            
            dest[(y*width) + x] = src[(y2*8) + x2];
        }
    }
}

/**
 *  네모(MCU) 하나를 풀기: 성분마다 필요한 8x8 네모를 모두 푼다
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_mcu()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_mcu()
 *  호출하는 곳 : JPEGDecode()
 *  호출하는 함수 : jpeg_decode_huff(), jpeg_idct(), jpeg_mcu_bitblt()
 */
int jpeg_decode_mcu(JPEG *jpeg)
{
    int scan,val;
    int h,v;
    int *p,hh,vv;
    int block[64],dest[64];

    // mcu_width x mcu_height 크기의 블록을 변환
    for(scan=0;scan<jpeg->scan_count;scan++)
    {
        hh = jpeg->scan_h[scan];
        vv = jpeg->scan_v[scan];
        for(v=0;v<vv;v++){
            for(h=0;h<hh;h++){

                // block (8x8) 디코딩 
                val = jpeg_decode_huff(jpeg , scan , block);
                
                // 역 DCT
                jpeg_idct(block,dest);

                // 리셈플링                
                // 쓰기 버퍼
                p = jpeg->mcu_buf + (scan * 32 * 32);
                
                // 확대 전송
                jpeg_mcu_bitblt(dest , p ,
                                jpeg->mcu_width,
                                jpeg->mcu_width * h / hh,
                                jpeg->mcu_height* v / vv,
                                jpeg->mcu_width * (h+1) / hh,
                                jpeg->mcu_height* (v+1) / vv);
            }
        }
    }
    return 0;
}

/**
 *  밝기와 색(YCbCr)을 빨강, 초록, 파랑으로 바꿔 그림에 넣기
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *           h (int) - 가로로 몇 번째 네모
 *           v (int) - 세로로 몇 번째 네모
 *  출력   : rgb (COLOR*) - 그림 전체
 *  반환   : int - 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode() → jpeg_decode_yuv()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode() → jpeg_decode_yuv()
 *  호출하는 곳 : JPEGDecode()
 */
int jpeg_decode_yuv(JPEG *jpeg,int h,int v,COLOR *rgb)
{
    int x0,y0,x,y,x1,y1;
    int *py,*pu,*pv;
    int Y,U,V,k;
    int R,G,B;
    int mw,mh,w;
    
    mw = jpeg->mcu_width;
    mh = jpeg->mcu_height;
    w = jpeg->width;
    
    x0 = h * jpeg->max_h * 8;
    y0 = v * jpeg->max_v * 8;

    x1 = jpeg->width - x0;
    if(x1 > mw)
        x1 = mw;
    y1 = jpeg->height - y0;
    if(y1 > mh)
        y1 = mh;
    
    py = jpeg->mcu_buf;
    pu = jpeg->mcu_buf + 1024;
    pv = jpeg->mcu_buf + 2048;
    

    for(y=0;y<y1;y++){
        for(x=0;x<x1;x++){
            k = y*mw+x;
            
            Y = py[ k ];
            U = pu[ k ];
            V = pv[ k ];
            
            R = 128 + ((Y*0x1000 + V*0x166E) / 4096) * 1300 / 1000;
            // [비트] 0~255를 벗어나면: 음수는 위 8비트가 0xFF라 XOR하면 0, 너무 크면 0xFF가 된다
            R = (R & 0xffffff00) ? (R >> 24) ^ 0xff : R;

            G = 128 + ((Y*0x1000 - V*0x0B6C) / 4096) * 1300 / 1000;
            // [비트] 위와 같다
            G = (G & 0xffffff00) ? (G >> 24) ^ 0xff : G;
            
            B = 128 + ((Y*0x1000 - V*4 + U*0x1C59) / 4096) * 1300 / 1000;
            // [비트] 위와 같다
            B = (B & 0xffffff00) ? (B >> 24) ^ 0xff : B;
            
            // RGB888 -> RGB565로 변환
            rgb[(y0+y)*w + (x0+x)] = RGB( R, G, B);
        }
    }
    return 0;
}

/**
 *  JPEG 자료구조에 저장된 정보를 이용하여 디코딩한 결과를 출력 버퍼에 저장
 *
 *  입력   : jpeg (JPEG*) - 풀기에 쓰는 자료구조
 *  출력   : pstOutputBuffer (COLOR*) - 그림 (가로 x 세로 픽셀). 미리 준비해 두어야 한다
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → JPEGDecode()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → JPEGDecode()
 *  호출하는 곳 : ProcessSystemCall(), decode_mjpeg_frame(), DrawBackgroundImage()
 *  호출하는 함수 : jpeg_decode_init(), jpeg_decode_mcu(), jpeg_decode_yuv()
 */
BOOL JPEGDecode(JPEG *jpeg,COLOR* pstOutputBuffer)
{
    int h_unit,v_unit;
    int mcu_count,h,v;
    
    // MCU 크기 계산
    if(jpeg_decode_init(jpeg))
        return FALSE; // 오류
    
    h_unit = jpeg->width / jpeg->mcu_width;
    v_unit = jpeg->height/ jpeg->mcu_height;
    if((jpeg->width  % jpeg->mcu_width) > 0){
        h_unit++;
    }
    if((jpeg->height % jpeg->mcu_height) > 0){
        v_unit++;
    }
    
    // 1 블록 변환
    mcu_count = 0;
    for(v=0;v<v_unit;v++){
        for(h=0;h<h_unit;h++){
            mcu_count++;
            jpeg_decode_mcu(jpeg);
            jpeg_decode_yuv(jpeg,h,v,pstOutputBuffer);
            
            if(jpeg->interval > 0 && mcu_count >= jpeg->interval){
                
                // RST 마커를 제외(FF hoge)
                // hoge 뒤에 붙은 FF도 제외
                // [비트] 비트 수를 8의 배수로 맞춰 바이트의 경계로 옮긴다 (아래 3비트만큼 버린다)
                jpeg->bit_remain -= (jpeg->bit_remain & 7);
                jpeg->bit_remain -= 8;
                
                jpeg->mcu_preDC[0] = 0;
                jpeg->mcu_preDC[1] = 0;
                jpeg->mcu_preDC[2] = 0;
                mcu_count = 0;
                
            }
        }
    }
    
    return TRUE;
}
