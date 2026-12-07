/* Windows-only native bridge for Zlauncher. No third-party dependencies. */
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <bcrypt.h>
#include <conio.h>
#include <io.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#pragma comment(lib,"bcrypt.lib")
/* 1 = entered, 0 = cancelled, -1 = too long. */
static int password(const char *label, char *out, size_t cap) {
    size_t n=0, excess=0; int c;
    SecureZeroMemory(out,cap);
    if (!_isatty(_fileno(stdin))) { fputs("[ERROR] Interactive console required.\n",stderr); return 0; }
    fputs(label, stderr); fflush(stderr);
    while ((c=_getch())!='\r') {
        if(c==27 || c==3 || c==EOF) { fputc('\n',stderr); return 0; }
        if(c==0 || c==224) { (void)_getch(); continue; }
        if(c==8) { if(excess) --excess; else if(n) out[--n]=0; continue; }
        if(c>=32 && c<127) { if(n+1>=cap) ++excess; else out[n++]=(char)c; }
    }
    fputc('\n',stderr); out[n]=0; return excess ? -1 : 1;
}
/* Local policy: ASCII digit zero satisfies both categories. */
static int password_policy(const char *p) {
    int digit=0, special=0;
    if(strlen(p)<8) { fputs("[ERROR] Password must contain at least 8 characters.\n",stderr); return 0; }
    for(;*p;++p) {
        unsigned char c=(unsigned char)*p;
        if(c>='0' && c<='9') digit=1;
        if(c=='0' || (c>=33 && c<=47) || (c>=58 && c<=64) || (c>=91 && c<=96) || (c>=123 && c<=126)) special=1;
    }
    if(!digit) fputs("[ERROR] Password must contain at least one number.\n",stderr);
    if(!special) fputs("[ERROR] Password must contain at least one special character.\n",stderr);
    return digit && special;
}
static int derive(const char *pass, const unsigned char *salt, unsigned char *out) {
    BCRYPT_ALG_HANDLE alg=NULL;
    NTSTATUS s=BCryptOpenAlgorithmProvider(&alg,BCRYPT_SHA256_ALGORITHM,NULL,BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if(s<0) return 0;
    s=BCryptDeriveKeyPBKDF2(alg,(PUCHAR)pass,(ULONG)strlen(pass),(PUCHAR)salt,16,600000,out,32,0);
    BCryptCloseAlgorithmProvider(alg,0); return s>=0;
}
int32_t zl_password(const uint8_t *path,int32_t create) {
    unsigned char record[48]={0}, hash[32]={0}; char p[256]={0}, q[256]={0}; int ok=0; FILE *f=NULL;
    if(create) {
        fputs("\nPassword requirements:\n  - Minimum 8 characters\n  - At least one number\n  - At least one special character\n  - Press Esc to cancel\n\n",stderr);
        for(;;) {
            int r=password("Password: ",p,sizeof p);
            if(!r) { fputs("[CANCELLED] Password entry cancelled.\n",stderr); goto done; }
            if(r<0) { fputs("[ERROR] Password exceeds 255 characters.\n",stderr); continue; }
            if(!password_policy(p)) continue;
            r=password("Confirm password: ",q,sizeof q);
            if(!r) { fputs("[CANCELLED] Password entry cancelled.\n",stderr); goto done; }
            if(r<0 || strcmp(p,q)) { fputs("[ERROR] Passwords do not match. Please try again.\n",stderr); continue; }
            break;
        }
        if(BCryptGenRandom(NULL,record,16,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0 || !derive(p,record,record+16)) { fputs("[ERROR] Failed to securely hash password.\n",stderr); goto done; }
        char temp[32768]; if(snprintf(temp,sizeof temp,"%s.tmp",path)<0 || strlen((const char*)path)+4>=sizeof temp) { fputs("[ERROR] Password file path too long.\n",stderr); goto done; }
        if(fopen_s(&f,temp,"wb") || !f) { fputs("[ERROR] Unable to open password record for writing.\n",stderr); goto done; }
        int wrote=fwrite(record,1,sizeof record,f)==sizeof record; int closed=fclose(f)==0; f=NULL;
        if(wrote && closed) ok=MoveFileExA(temp,(const char*)path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
        if(!ok) { DeleteFileA(temp); fputs("[ERROR] Unable to save password record.\n",stderr); }
    } else {
        if(fopen_s(&f,(const char*)path,"rb") || !f) { fputs("[ERROR] Cannot open password record.\n",stderr); goto done; }
        if(fread(record,1,sizeof record,f)!=sizeof record || fgetc(f)!=EOF || ferror(f)) { fputs("[ERROR] Invalid password record.\n",stderr); goto done; }
        fclose(f); f=NULL;
        for(;;) {
            int r=password("Password: ",p,sizeof p);
            if(!r) { fputs("[CANCELLED] Password entry cancelled.\n",stderr); goto done; }
            if(r<0) { fputs("[ERROR] Password exceeds 255 characters.\n",stderr); continue; }
            if(!derive(p,record,hash)) { fputs("[ERROR] Failed to securely verify password.\n",stderr); goto done; }
            unsigned char diff=0; for(int i=0;i<32;i++) diff|=record[i+16]^hash[i];
            if(!diff) { ok=1; break; }
            fputs("[ERROR] Incorrect password. Try again or press Esc to cancel.\n",stderr);
        }
    }
 done: if(f) fclose(f); SecureZeroMemory(p,sizeof p); SecureZeroMemory(q,sizeof q); SecureZeroMemory(hash,sizeof hash); SecureZeroMemory(record,sizeof record); return ok;
}
int32_t zl_spawn(const uint8_t *java,uint8_t *cmd,const uint8_t *cwd,const uint8_t *threads,int32_t mesa) {
    char env[64]; STARTUPINFOA si={0}; PROCESS_INFORMATION pi={0}; si.cb=sizeof si;
    snprintf(env,sizeof env,"LP_NUM_THREADS=%s",threads);
    if(mesa && (_putenv("GALLIUM_DRIVER=llvmpipe") || _putenv(env) || _putenv("MESA_GL_VERSION_OVERRIDE=3.3") || _putenv("LIBGL_ALWAYS_SOFTWARE=1"))) return 0;
    char debug_value[8]={0};
    DWORD debug_len=GetEnvironmentVariableA("ZLAUNCHER_DEBUG",debug_value,sizeof debug_value);
    if(debug_len==1 && debug_value[0]=='1') {
        char console_java[32768];
        const char *path=(const char*)java;
        size_t n=strlen(path);
        if(n>=sizeof console_java || n<9 || _stricmp(path+n-9,"javaw.exe")!=0) {
            fputs("[DEBUG] Expected a javaw.exe path.\n",stderr); return 0;
        }
        memcpy(console_java,path,n-9); strcpy(console_java+n-9,"java.exe");
        fprintf(stderr,"[DEBUG] Starting %s in console mode\n",console_java);
        if(!CreateProcessA(console_java,(char*)cmd,NULL,NULL,FALSE,0,NULL,(const char*)cwd,&si,&pi)) {
            fprintf(stderr,"[DEBUG] CreateProcess error %lu\n",GetLastError()); return 0;
        }
        CloseHandle(pi.hThread);
        DWORD code=0; DWORD wait=WaitForSingleObject(pi.hProcess,INFINITE);
        BOOL got=GetExitCodeProcess(pi.hProcess,&code); CloseHandle(pi.hProcess);
        if(wait!=WAIT_OBJECT_0 || !got) { fputs("[DEBUG] Cannot obtain Java exit status.\n",stderr); return 0; }
        fprintf(stderr,"[DEBUG] Java exit code: %lu\n",code); return code==0;
    }
    if(!CreateProcessA((const char*)java,(char*)cmd,NULL,NULL,FALSE,DETACHED_PROCESS|CREATE_NEW_PROCESS_GROUP,NULL,(const char*)cwd,&si,&pi)) { fprintf(stderr,"CreateProcess error %lu\n",GetLastError()); return 0; }
    fprintf(stderr,"Minecraft process started (PID %lu).\n",pi.dwProcessId);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return 1;
}

/* Exclusive creation: never clean up a directory owned by another invocation. */
int32_t zl_create_dir(const uint8_t *path) {
    wchar_t wide[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char*)path, -1, wide, 4096)) return 0;
    return CreateDirectoryW(wide, NULL) != 0;
}

/* Structural PNG validation, not a DEFLATE decoder. */
static uint32_t png_be(const uint8_t *p) {
    return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
}
static uint32_t png_crc(const uint8_t *p, size_t n) {
    uint32_t crc=0xffffffffu;
    while(n--) { crc ^= *p++; for(int j=0;j<8;j++) crc=(crc>>1) ^ (0xedb88320u & (0u-(crc&1u))); }
    return ~crc;
}
int32_t zl_png(const uint8_t *p, int64_t size) {
    static const uint8_t sig[8]={137,80,78,71,13,10,26,10};
    if(size<33 || size>1048576 || memcmp(p,sig,8)) return 0;
    size_t n=(size_t)size, off=8;
    int ihdr=0, plte=0, idat=0, ended=0, color=0, depth=0;
    size_t compressed=0;
    while(n-off>=12) {
        uint32_t len=png_be(p+off);
        if(len>n-off-12) return 0;
        const uint8_t *t=p+off+4, *d=t+4;
        for(int j=0;j<4;j++) if(!((t[j]>='A'&&t[j]<='Z')||(t[j]>='a'&&t[j]<='z'))) return 0;
        if(t[2]&32) return 0;
        if(png_crc(t,(size_t)len+4)!=png_be(d+len)) return 0;
        off+=(size_t)len+12;
        if(!ihdr && memcmp(t,"IHDR",4)) return 0;
        if(!memcmp(t,"IHDR",4)) {
            if(ihdr || len!=13 || png_be(d)!=64 || (png_be(d+4)!=32 && png_be(d+4)!=64)) return 0;
            depth=d[8]; color=d[9];
            if(!((color==0&&(depth==1||depth==2||depth==4||depth==8||depth==16)) || (color==3&&(depth==1||depth==2||depth==4||depth==8)) || ((color==2||color==4||color==6)&&(depth==8||depth==16)))) return 0;
            if(d[10]||d[11]||d[12]>1) return 0;
            ihdr=1;
        } else if(!memcmp(t,"PLTE",4)) {
            if(plte||idat||!len||len>768||len%3||color==0||color==4||(color==3&&len/3>(1u<<depth))) return 0;
            plte=1;
        } else if(!memcmp(t,"IDAT",4)) {
            if(ended||(color==3&&!plte)) return 0;
            idat=1; compressed+=len;
        } else if(!memcmp(t,"IEND",4)) {
            return len==0 && idat && compressed>=6 && off==n;
        } else {
            if(!(t[0]&32)) return 0; /* unknown critical chunk */
            if(idat) ended=1;
        }
    }
    return 0;
}

/* Load the native installer DLL from the executable directory, not PATH. */
int32_t zl_install(const uint8_t *mc,const uint8_t *java,const uint8_t *version) {
    wchar_t dll[32768]; DWORD n=GetModuleFileNameW(NULL,dll,32768);
    if(!n || n>=32768) return 0;
    wchar_t *slash=wcsrchr(dll,L'\\'); if(!slash)return 0; slash[1]=0;
    if(wcscat_s(dll,32768,L"zl-install.dll"))return 0;
    HMODULE module=LoadLibraryExW(dll,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module){fprintf(stderr,"Cannot load zl-install.dll beside launcher (Win32 error %lu)\n",GetLastError());return 0;}
    typedef int32_t (__cdecl *installer_fn)(const uint8_t *,const uint8_t *,const uint8_t *);
    installer_fn install=(installer_fn)GetProcAddress(module,"zl_install");
    if(!install){fputs("zl-install.dll does not export zl_install\n",stderr);FreeLibrary(module);return 0;}
    fprintf(stderr,"[INSTALL] Starting %s\n",(const char*)version); fflush(stderr);
    int32_t result=install(mc,java,version);
    fprintf(stderr,"[INSTALL] %s returned %ld\n",(const char*)version,(long)result); fflush(stderr);
    FreeLibrary(module);return result==1;
}

/* Per-launch preferences read by the native installer DLL. */
int32_t zl_preferences(int32_t preset,int32_t small,int32_t java_mode) {
    if(preset<0 || preset>3 || (small!=0 && small!=1) || java_mode<0 || java_mode>2) return 0;
    /* An explicit debug environment setting takes precedence over the menu. */
    char debug[8]={0}; DWORD n=GetEnvironmentVariableA("ZLAUNCHER_DEBUG",debug,sizeof debug);
    if(java_mode && !(n==1 && debug[0]=='1') && !SetEnvironmentVariableA("ZLAUNCHER_DEBUG",java_mode==2?"1":"0")) return 0;
    wchar_t value[2]={(wchar_t)(L'0'+preset),0};
    return SetEnvironmentVariableW(L"ZL_GRAPHICS_PRESET",value) &&
           SetEnvironmentVariableW(L"ZL_RESOLUTION",small?L"640x480":L"800x600");
}
