/**
 *  파일 : MODULE/ftp.c
 *
 *  전체 기능 : FTP 클라이언트: 콘솔에서 FTP 서버에 접속하여 파일 목록을 보고 내려받는다
 *    연결은 둘이다. 하나(sock)로는 명령과 답을, 다른 하나(dtpSock)로는 파일 목록과 내용을 주고받는다
 *    명령: open(접속) ls(목록) get(받기) cd pwd hash quit bye. put(올리기)과 !는 구현되어 있지 않다
 *
 *  이 파일을 쓰는 곳 : ConsoleShell.c, DriverInf.c
 */
#include "ftp.h"
#include "../Console.h"
#include "../DynamicMemory.h"
#include "../FAT32/fat_filelib.h"
#include "../NETPROTOCOL/socket.h"
#include "../Utility.h"
//////////////////////////////////////////////begin ftp

// Map Ftp Command to Handler
FtpCmdHandler ftpCmdHandler[] = { { CMD_OPEN, openCon }, { CMD_LIST, list }, {
		CMD_PUT, put }, { CMD_GET, get }, { CMD_CD, cd }, { CMD_PWD, pwd }, {
		CMD_HASH, hash }, { CMD_QUIT, quit }, { CMD_BYE, bye }, { CMD_SHELL,
		shellEscape }, };

/**
 *  디버그 방식일 때만 글자 찍기
 *
 *  입력   : msg (char*) - 글자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → initializeFtpClient() → debug()
 *  호출하는 곳 : initializeFtpClient(), get(), cd(), quit(), pwd(), hash()
 *  호출하는 함수 : printf()
 */
void debug(char *msg) {
	if (mode == MODE_DEBUG) {
		printf("[debug] : %s \n", msg);
	}
}

/**
 *  서버 이름으로 접속하기 (DNS로 주소를 찾는다)
 *
 *  입력   : hostName (char*) - 서버 이름
 *           port (short) - 포트
 *  반환   : int - 소켓, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] openCon() → connectServer()
 *  호출하는 곳 : openCon(), get()
 *  호출하는 함수 : gethostbyname(), socket(), printf(), htons(), memcpy(), net_proto_ip_print(), connect()
 */
int connectServer(char *hostName, short port) {

	hostent *host;
	sockaddr_in serverSock;

	// Check info about remote computer
	if ((host = gethostbyname((char *) hostName)) == NULL) {

		return -1;
	}

	int ncsock;
	// Create socket
	if ((ncsock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == -1) {
		printf("Cant create socket\n");
		return -1;
	}

	// Fill structure sockaddr_in
	// 1) Family of protocols
	serverSock.sin_family = AF_INET;
	// 2) Number of server port
	serverSock.sin_port = htons(port);
	// 3) Setup ip address of server, where we want to connect
	memcpy(&(serverSock.sin_addr), host->h_addr, host->h_length);

	net_proto_ip_print(serverSock.sin_addr);

	// Now we are able to connect to remote server
	if (connect(ncsock, (struct sockaddr *) &serverSock, sizeof(serverSock))
			== -1) {
		printf("Connection cant be estabilished ->\n");
		return -1;
	}
	return ncsock;
}

/**
 *  IP 주소로 접속하기 (자료 연결에 쓴다)
 *
 *  입력   : ip (char*) - IP 주소 글자
 *           port (short) - 포트
 *  반환   : int - 소켓, 실패하면 -1
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list() → connectServer2()
 *  호출하는 곳 : list()
 *  호출하는 함수 : socket(), printf(), htons(), net_proto_ip_convert(), net_proto_ip_print(), connect()
 */
int connectServer2(char *ip, short port) {

	sockaddr_in serverSock;

	int ncsock;
	// Create socket
	if ((ncsock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == -1) {
		printf("Cant create socket\n");
		return -1;
	}

	// Fill structure sockaddr_in
	// 1) Family of protocols
	serverSock.sin_family = AF_INET;
	// 2) Number of server port
	serverSock.sin_port = htons(port);
	// 3) Setup ip address of server, where we want to connect
	serverSock.sin_addr = net_proto_ip_convert(ip);

	net_proto_ip_print(serverSock.sin_addr);

	// Now we are able to connect to remote server
	if (connect(ncsock, (struct sockaddr *) &serverSock, sizeof(serverSock))
			== -1) {
		printf("Connection cant be estabilished ->\n");
		return -1;
	}

	return ncsock;
}


/**
 *  서버에 명령 한 줄 보내기
 *
 *  입력   : sock (int) - 명령을 주고받는 소켓
 *           protocol (char*) - 명령
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list() → sendProtocol()
 *  호출하는 곳 : openCon(), passiveMode(), list(), get(), cd(), quit(), pwd()
 *  호출하는 함수 : send(), strlen(), printf()
 */
static void sendProtocol(int sock, char *protocol) {

	if (send(sock, protocol, strlen(protocol), 0) != strlen(protocol)) {
		printf("send failed");
		return;
	}
}

/**
 *  서버의 답 받기
 *
 *  입력   : sock (int) - 명령을 주고받는 소켓
 *           bufferSize (int) - recvBuffer의 크기
 *  출력   : recvBuffer (char*) - 답. 끝에 0을 붙인다
 *  반환   : int - 바이트 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list() → recvProtocol()
 *  호출하는 곳 : openCon(), passiveMode(), list(), get(), cd(), quit(), pwd()
 *  호출하는 함수 : recv()
 */
static int recvProtocol(int sock, char *recvBuffer, int bufferSize) {
	int recvLen;

	if ((recvLen = recv(sock, recvBuffer, bufferSize - 1, 0)) <= 0) {
		return 0;
	}

	if (recvLen < 0)
		return recvLen;

	recvBuffer[recvLen] = '\0';

	return recvLen;
}

/**
 *  자료 연결로 오는 내용을 파일로 저장하기
 *
 *  입력   : sock (int) - 명령을 주고받는 소켓
 *           dptsock (int) - 자료 연결 소켓
 *           filePath (char*) - 저장할 경로
 *           fileSize (unsigned int) - 서버가 알려 준 파일 크기
 *           hashFlag (int) - 진행 표시(#)를 할지. 쓰지 않는다
 *  반환   : unsigned int - 받은 바이트 수, 파일을 만들 수 없으면 0
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] get() → downloadFile()
 *  호출하는 곳 : get()
 *  호출하는 함수 : printf(), fl_fopen(), recv(), fl_fwrite(), fl_fclose()
 */
unsigned int downloadFile(int sock,int dptsock, char *filePath, unsigned int fileSize,int hashFlag)
{
	char readBuffer[TEMP_BUFFER_SIZE];
	int readBytes, totalBytes, numHash,cnt;

	printf("downloadFile %s\n",filePath);

	FL_FILE *fd = fl_fopen(filePath, "wb");
	if(fd == 0)
		return 0;

	 cnt = totalBytes = numHash = 0;
	 while (1)
	 {
		 readBytes = recv(dptsock, readBuffer, TEMP_BUFFER_SIZE, 0);

		 if (readBytes <= 0)
		 {
			break;
		 }

		 cnt = fl_fwrite(readBuffer, 1,readBytes,fd);
		 if(cnt <= 0)
		 {
			 printf("fl_fwrite fail %d\n",readBytes);
		 }

		 totalBytes += readBytes;

		 printf("readBytes %d cnt %d fileSize %d totalBytes %d\n",readBytes,cnt,fileSize,totalBytes);

		 if(totalBytes >= (fileSize-1))
			 break;
	 }

	 fl_fclose(fd);

	 printf("downloadFile end\n");

	 return totalBytes;
}

/**
 *  파일 올리기 (구현 안 됨: 몸통이 주석이고, 돌려주는 값도 없다)
 *
 *  입력   : sock (int) - 명령을 주고받는 소켓
 *           filePath (char*) - 파일 경로
 *           hashFlag (int) - 진행 표시(#)를 할지. 쓰지 않는다
 *  반환   : unsigned int - 정해지지 않은 값
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
unsigned int uploadFile(int sock, char *filePath, int hashFlag) {
	/*	char readBuffer[TEMP_BUFFER_SIZE];
	 unsigned int readBytes, totalBytes, numHash;

	 int fd = open(filePath, O_RDONLY);

	 totalBytes = numHash = 0;
	 while ((readBytes = read(fd, readBuffer, TEMP_BUFFER_SIZE)) > 0) {
	 write(sock, readBuffer, readBytes);
	 totalBytes += readBytes;

	 if (hashFlag) {
	 if ((totalBytes/TEMP_BUFFER_SIZE) > numHash) {
	 numHash++;
	 printf("#");
	 }
	 }
	 }
	 close(fd);
	 printf("\n");

	 return totalBytes;*/
}

// sock - PI socket ,  dtpSock - DTP socket
int sock, dtpSock;
int mode = 1;
int hashFlag;


/**
 *  실행 옵션 "-d"면 디버그 방식으로
 *
 *  입력   : option (const char*) - 옵션 글자
 *  반환   : int - 정해진 방식
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : strcmp()
 */
int modeCheck(const char *option) {
	if (!strcmp(option, "-d")) {
		// debug mode
		mode = MODE_DEBUG;
	} else {
		mode = MODE_NORMAL;
	}
	return mode;
}

/**
 *  처음 값을 정하고 화면 지우기
 *
 *  기능   : initialize ftp client
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → initializeFtpClient()
 *  호출하는 곳 : startFtpClient()
 *  호출하는 함수 : debug(), ClearScreen(), SetCursor()
 */
void initializeFtpClient() {
	hashFlag = 1;
	debug("initialized");

	 ClearScreen();
	 SetCursor( 0, 1 );
}
/**
 *  FTP 클라이언트 실행: "quit"을 칠 때까지 명령을 받아 처리한다
 *
 *  기능   : ftp client start
 *  입력   : ip (char*) - 쓰지 않는다
 *           port (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient()
 *  호출하는 곳 : ftpmain()
 *  호출하는 함수 : memset(), initializeFtpClient(), printf(), GUICommandShell(), commandHandle(), strcmp()
 */
void startFtpClient(char *ip, char *port) {
	char cmd[COMMAND_MAX_SIZE];
	memset(cmd,0,COMMAND_MAX_SIZE);

	initializeFtpClient();

	while (1)
	{
		 printf("ftp>");
		 GUICommandShell(cmd);
		 // call handler
		 commandHandle(cmd);

		 if(strcmp(cmd,"quit") == 0)
			 break;

		memset(cmd,0,COMMAND_MAX_SIZE);

	 }

}

/**
 *  명령 이름에 맞는 함수 부르기
 *
 *  기능   : map command to handler
 *  입력   : cmd (char*) - 명령 글자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle()
 *  호출하는 곳 : startFtpClient()
 *  호출하는 함수 : strcmp()
 */
void commandHandle(char *cmd) {
	int i;
	int numCmd = sizeof(ftpCmdHandler) / sizeof(FtpCmdHandler);

	for (i = 0; i < numCmd; i++) {
		if (!strcmp(cmd, ftpCmdHandler[i].cmd)) {
			(*(ftpCmdHandler[i].handler))(cmd);
			break;
		}
	}
}

/**
 *  모르는 명령일 때 찍기 (부르는 곳이 없다)
 *
 *  입력   : cmd (char*) - 명령 글자
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : printf()
 */
void defaultHandler(char *cmd) {
	printf("default handler: %s\n", cmd);
}

/**
 *  서버 이름, 포트, 사용자 이름, 비밀번호를 물어 접속하기 (명령 "open")
 *
 *  기능   : ftp server connect
 *           비밀번호는 화면에 그대로 보이고, 암호화하지 않고 보낸다
 *  입력   : openCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] openCon()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : printf(), GUICommandShell(), connectServer(), atoi(), recvProtocol(), printMessage(), sprintf(), send(), strlen(), sendProtocol(), memset()
 */
void openCon(char *openCmd) {
	char hostname[26], serverPort[16];
	char cmd[BUFFER_SIZE];
	char sendBuffer[BUFFER_SIZE];
	char recvBuffer[BUFFER_SIZE];

	printf("\nhostname: ");
	GUICommandShell(hostname);

	printf("serverPort: ");
	GUICommandShell(serverPort);

	sock = connectServer(hostname, atoi(serverPort));

	int len = recvProtocol(sock, recvBuffer, BUFFER_SIZE - 1);
	printMessage(recvBuffer,len);

	// send user name
	printf("\nName: ");
	GUICommandShell(cmd);

	sprintf(sendBuffer, "User %s\r\n", cmd);
	send(sock, sendBuffer, strlen(sendBuffer), 0);
	//sendProtocol(sock, sendBuffer);
	len = recvProtocol(sock, recvBuffer, BUFFER_SIZE - 1);
	printMessage(recvBuffer,len);

	// send password
	printf("\nPassword: ");
	GUICommandShell(cmd);

	sprintf(sendBuffer, "PASS %s\r\n", cmd);

	sendProtocol(sock, sendBuffer);
	len = recvProtocol(sock, recvBuffer, BUFFER_SIZE - 1);
	printMessage(recvBuffer,len);

	// get server os information
	memset(sendBuffer, 0, BUFFER_SIZE);
	sprintf(sendBuffer, "SYST%s", END_OF_PROTOCOL);
	sendProtocol(sock, sendBuffer);
	len = recvProtocol(sock, recvBuffer, BUFFER_SIZE - 1);
	printMessage(recvBuffer,len);

}

/**
 *  자료 연결에 쓸 주소와 포트 받기 (PASV)
 *
 *  기능   : send EPSV or PASS to Server
 *           서버의 답 "227 … (h1,h2,h3,h4,p1,p2)"에서 주소와 포트를 꺼낸다. 포트 = p1 × 256 + p2
 *  입력   : 없음
 *  출력   : ip (char*) - IP 주소 글자
 *           port (int*) - 포트
 *  반환   : bool - 성공이면 true
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list() → passiveMode()
 *  호출하는 곳 : list(), get()
 *  호출하는 함수 : memset(), sprintf(), sendProtocol(), recvProtocol(), printf(), strstr(), atoi()
 */
bool passiveMode(char *ip, int *port) {
	 char sendBuffer[BUFFER_SIZE];
	 char recvBuffer[BUFFER_SIZE];
	 char *findstr;

	 memset(sendBuffer, 0, BUFFER_SIZE);
	 memset(recvBuffer, 0, BUFFER_SIZE);

	 int host0, host1, host2, host3;
	 int port0, port1;

	 sprintf(sendBuffer, "PASV%s", END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);

	 int passiveLen = 0;

	 {
		 passiveLen = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
		 if(passiveLen <= 0)
			 return false;

		 recvBuffer[passiveLen] = 0;

		 printf("\n%s\n",recvBuffer);

		 findstr = strstr(recvBuffer,(char*)"227");
	 }

	 int array[10] = {0,};

	 int k=0;
	 int pos = 0;
	 while(1)
	 {
		 if (passiveLen <= pos)
			 return false;

		 if(findstr[pos] == '(')
			 break;

		 pos++;
	 }

	 k=0;
	 pos++;

	 char word[20];
	 int wordindex = 0;
	 while(1)
	 {
		 if (passiveLen <= pos)
			 return false;

		 if (k >= 20)
			 return false;


		 word[k] = findstr[pos];

		 if(word[k] == ',' || word[k] == ')')
		 {
			 char check = word[k];

			 word[k] = 0;
		//	 printf("%d\n",atoi(word));
			 array[wordindex] = atoi(word);
			 wordindex++;
			 k = 0;

			 if(check == ')')
				 break;
		 }
		 else
		 {
			 k++;
		 }

		 pos++;

		 if(pos >= passiveLen)
			 break;
	 }

	 sprintf(ip, "%d.%d.%d.%d", array[0], array[1], array[2], array[3]);
	 *port = array[4]*256 + array[5];

	 printf("\nip %s port %d\n",ip,*port);

	 return true;
}

/**
 *  서버의 파일 목록 보기 (명령 "ls")
 *
 *  기능   : get remote working directory file list
 *  입력   : listCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 곳 : Inf_ReadParams()(주소를 넘김)
 *  호출하는 함수 : passiveMode(), printf(), sprintf(), sendProtocol(), recvProtocol(), printMessage(), connectServer2(), sclose()
 */
void list(char *listCmd) {
	int port;
	int len;
	char ip[16];
	char sendBuffer[BUFFER_SIZE];
	char recvBuffer[BUFFER_SIZE * 8];

	// recv server response and parsing
	bool ret = passiveMode(ip, &port);
	if(ret == false)
	{
		printf("Passive Failed\n");
		return ;
	}

	// send LIST command to PI server
	sprintf(sendBuffer, "LIST%s", END_OF_PROTOCOL);
	sendProtocol(sock, sendBuffer);

	len = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	printMessage(recvBuffer,len);

	// recv complete message from PI server
	len = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	printMessage(recvBuffer,len);

	// connect to DTP
	dtpSock = connectServer2(ip, port);

	// recv file list from DTP
	len = recvProtocol(dtpSock, recvBuffer, BUFFER_SIZE * 8);
	printMessage(recvBuffer,len);

	sclose(dtpSock);

}

/**
 *  파일 받기 (명령 "get")
 *
 *  기능   : file download
 *           크기를 묻고(SIZE), 그대로 받기로 정하고(TYPE I), 처음부터(REST 0) 받아(RETR) 저장한다
 *  입력   : getCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] get()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : memcpy(), GUICommandShell(), sprintf(), debug(), printf(), passiveMode(), sendProtocol(), recvProtocol(), printMessage(), atoi() 외 3개
 */
void get(char *getCmd) {
	 int port;
	 unsigned int fileSize;
	 char ip[16], filePath[FILENAME_SIZE], fileName[50];
	 char sendBuffer[BUFFER_SIZE];
	 char recvBuffer[BUFFER_SIZE];

	 memcpy(filePath,"",2);

	 GUICommandShell(fileName);
	 sprintf(getCmd, "%*s %s%*c", fileName);
	 sprintf(filePath, "%s/%s", filePath, fileName);

	 debug("get");
	 printf("fileName: %s\n", fileName);
	 printf("filePath: %s\n", filePath);

	 if(passiveMode(ip, &port) == false)
	 {
		 printf("passiveMode Fail\n");
		 return ;
	 }

	 // request server for transfer start - RETR fileName
	 sprintf(sendBuffer, "SIZE %s%s", fileName, END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);
	 int sizelen = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer,sizelen);

	 char sizebuff[10];
	 memcpy(sizebuff,recvBuffer+3,sizelen-3);
	 sizebuff[9] = 0;
	 fileSize = atoi(sizebuff);
	 //
	 // sscanf(strchr(recvBuffer, '(')+1, "%u", &fileSize);
	 printf("fileSize: %d\n", atoi(sizebuff));

	 sprintf(sendBuffer, "TYPE %s%s", "I", END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);
	 sizelen = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer,sizelen);

	 sprintf(sendBuffer, "REST %s%s", "0", END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);
	 sizelen = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer,sizelen);

	 sprintf(sendBuffer, "RETR %s%s", fileName, END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);
	 recvProtocol(sock, recvBuffer, BUFFER_SIZE);

	 // connect to DTP
	 dtpSock = connectServer(ip, port);
	 // download file from DTP
	 downloadFile(sock,dtpSock, filePath, fileSize, hashFlag);

	 // recv complete message from PI server
	 sizelen = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer,sizelen);

	 sclose(dtpSock);
}

/**
 *  파일 올리기 (구현 안 됨: 몸통이 주석이다)
 *
 *  기능   : file upload
 *  입력   : putCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] put()
 *  등록된 표 : ftpCmdHandler
 */
void put(char *putCmd) {
/*	 int port;
	 unsigned int fileSize;
	 char ip[16], filePath[FILENAME_SIZE], fileName[50];
	 char sendBuffer[BUFFER_SIZE];
	 char recvBuffer[BUFFER_SIZE];



	 sscanf(putCmd, "%*s %s%*c", fileName);

	 // get local current working directory
	 //getcwd(filePath, FILENAME_SIZE);

	 memcpy(filePath,"/",2);

	 sscanf(putCmd, "%*s %s%*c", fileName);
	 sprintf(filePath, "%s/%s", filePath, fileName);

	 debug("put");
	 debug(filePath);

	 passiveMode(ip, &port);

	 // connect to DTP
	 dtpSock = connectServer(ip, port);

	 // request server for transfer start - STOR fileName
	 sprintf(sendBuffer, "STOR %s%s", fileName, END_OF_PROTOCOL);
	 sendProtocol(sock, sendBuffer);
	 recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer);

	 // file upload to DTP
	 fileSize = uploadFile(dtpSock, filePath, hashFlag);

	 sclose(dtpSock);

	 /// recv complete message from PI server
	 recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	 printMessage(recvBuffer);*/
}

/**
 *  서버의 폴더 옮기기 (명령 "cd")
 *
 *  기능   : change remote working directory
 *  입력   : cdCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] cd()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : debug(), GUICommandShell(), sprintf(), sendProtocol(), recvProtocol(), printMessage()
 */
void cd(char *cdCmd) {
	char sendBuffer[BUFFER_SIZE];
	char recvBuffer[BUFFER_SIZE];
	debug("cd");

	GUICommandShell(recvBuffer);
	sprintf(cdCmd, "%*s %s%*c", recvBuffer);
	debug(recvBuffer);

	sprintf(sendBuffer, "CWD %s%s", recvBuffer, END_OF_PROTOCOL);
	sendProtocol(sock, sendBuffer);
	int len = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	printMessage(recvBuffer,len);
}

/**
 *  접속 끝내기 (명령 "quit")
 *
 *  기능   : ftp client exit
 *  입력   : quitCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] quit()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 곳 : bye()
 *  호출하는 함수 : debug(), sprintf(), sendProtocol(), recvProtocol(), printMessage(), sclose()
 */
void quit(char *quitCmd) {
	char sendBuffer[BUFFER_SIZE];
	char recvBuffer[BUFFER_SIZE];
	debug("quit");

	sprintf(sendBuffer, "QUIT%s", END_OF_PROTOCOL);
	sendProtocol(sock, sendBuffer);
	int len = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	printMessage(recvBuffer,len);

	sclose(sock);

}

/**
 *  접속 끝내기 (quit과 같다)
 *
 *  기능   : same quit
 *  입력   : byeCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] bye()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : quit()
 */
void bye(char *byeCmd) {
	quit(0);
}

/**
 *  서버의 지금 폴더 보기 (명령 "pwd")
 *
 *  기능   : get remote working directory
 *  입력   : pwdCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] pwd()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : debug(), sprintf(), sendProtocol(), recvProtocol(), printMessage()
 */
void pwd(char *pwdCmd) {
	char sendBuffer[BUFFER_SIZE];
	char recvBuffer[BUFFER_SIZE];
	debug("pwd");

	sprintf(sendBuffer, "PWD%s", END_OF_PROTOCOL);
	sendProtocol(sock, sendBuffer);
	int len = recvProtocol(sock, recvBuffer, BUFFER_SIZE);
	printMessage(recvBuffer,len);
}

/**
 *  진행 표시 켜고 끄기 (명령 "hash")
 *
 *  기능   : hash option on/off
 *  입력   : hashCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] hash()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : debug(), printMessage()
 */
void hash(char *hashCmd) {
	debug("hash");
	hashFlag = !hashFlag;

	if (hashFlag == 0) {
		printMessage("hash off\n",8);
	} else {
		printMessage("hash on\n",8);
	}
}

/**
 *  셸 명령 실행 (구현 안 됨)
 *
 *  기능   : shell command - not implemented
 *  입력   : shellCmd (char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → [gs_vstCommandTable] Ftp() → (태스크) ftpmain() → startFtpClient() → commandHandle() → [ftpCmdHandler] shellEscape()
 *  등록된 표 : ftpCmdHandler
 *  호출하는 함수 : printMessage()
 */
void shellEscape(char *shellCmd) {
	printMessage("not implemented",15);
}

/**
 *  글자를 정한 길이만큼 찍기
 *
 *  입력   : msg (char*) - 글자
 *           len (int) - 바이트 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind() → dm_start_file() → Inf_ReadParams() → (콜백) list() → printMessage()
 *  호출하는 곳 : openCon(), list(), get(), cd(), quit(), pwd(), hash(), shellEscape()
 *  호출하는 함수 : printf()
 */
void printMessage(char *msg,int len)
{
	int i=0;
	while(1)
	{
		if(i == len)
			break;

		printf("%c", msg[i]);
		i++;
	}
}

//////////////////////////////////////////////end ftp
