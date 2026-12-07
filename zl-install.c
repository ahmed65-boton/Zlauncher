/* Zlauncher native installer DLL, Windows x64. No PowerShell dependency.
 * ABI: int32_t zl_install(const uint8_t *root, const uint8_t *java,
 *                         const uint8_t *version); arguments are UTF-8 C strings.
 * Dependencies: WinHTTP, BCrypt, cJSON, libzip (build both static).
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <ctype.h>
#include <limits.h>
#include <cjson/cJSON.h>
#include <zip.h>

#define P 4096
#define JSON_MAX (64u * 1024u * 1024u)
#define DOWNLOAD_MAX (2ULL * 1024 * 1024 * 1024)
#define J cJSON
#define EACH(v,a) cJSON_ArrayForEach(v,a)
typedef wchar_t Path[P];
typedef struct { Path root; HINTERNET session; } Context;

static void stage(const char *msg) { fprintf(stderr,"[INSTALL] %s\n",msg); fflush(stderr); }
static int fail(const char *msg) { fprintf(stderr,"[INSTALL] %s\n",msg); return 0; }
static int failpath(const char *msg,const wchar_t *p) { fprintf(stderr,"[INSTALL] %s: %ls\n",msg,p); return 0; }
static int fmt(char *out,size_t n,const char *f,...) { va_list a; va_start(a,f); int r=vsnprintf(out,n,f,a); va_end(a); return r>=0&&(size_t)r<n; }
static int wfmt(wchar_t *out,size_t n,const wchar_t *f,...) { va_list a; va_start(a,f); int r=_vsnwprintf_s(out,n,_TRUNCATE,f,a); va_end(a); return r>=0&&(size_t)r<n; }
static int widen(const char *s,Path out) { return s && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s,-1,out,P)>0; }
static int utf8(const wchar_t *s,char *out,size_t n) { return n<=INT_MAX && WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s,-1,out,(int)n,NULL,NULL)>0; }
static int join(Path out,const wchar_t *a,const wchar_t *b) { return wfmt(out,P,L"%ls\\%ls",a,b); }
static int parent(const wchar_t *p,Path out) { if(wcslen(p)>=P) return 0; wcscpy(out,p); wchar_t *s=wcsrchr(out,L'\\'); if(!s)return 0; if(s==out+2&&out[1]==L':')s[1]=0; else *s=0; return *out!=0; }
static int isfile(const wchar_t *p) { DWORD a=GetFileAttributesW(p); return a!=INVALID_FILE_ATTRIBUTES && !(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)); }
static int isdir(const wchar_t *p) { DWORD a=GetFileAttributesW(p); return a!=INVALID_FILE_ATTRIBUTES && (a&FILE_ATTRIBUTE_DIRECTORY) && !(a&FILE_ATTRIBUTE_REPARSE_POINT); }
static int exists(const wchar_t *p) { return GetFileAttributesW(p)!=INVALID_FILE_ATTRIBUTES; }
static int mkdirs(const wchar_t *p) { Path d; if(isdir(p))return 1; if(exists(p)||!parent(p,d)||!wcscmp(p,d)||!mkdirs(d))return 0; return CreateDirectoryW(p,NULL)||isdir(p); }
static int ensure_parent(const wchar_t *p) { Path d; return parent(p,d)&&mkdirs(d); }
static int fullpath(const char *s,Path out) { Path in; if(!widen(s,in))return 0; DWORD n=GetFullPathNameW(in,P,out,NULL); return n>0&&n<P; }
/* Reject traversal, ADS, device names and ambiguous Windows path components. */
static int component_ok(const char *p,size_t n) {
    if(!n||p[n-1]=='.'||p[n-1]==' '||p[0]==' ')return 0;
    char stem[16]; size_t k=0;
    while(k<n&&p[k]!='.'&&k<sizeof(stem)-1){stem[k]=(char)toupper((unsigned char)p[k]);k++;}stem[k]=0;
    if(!strcmp(stem,"CON")||!strcmp(stem,"PRN")||!strcmp(stem,"AUX")||!strcmp(stem,"NUL")||!strcmp(stem,"CONIN$")||!strcmp(stem,"CONOUT$"))return 0;
    if(k==4&&(!strncmp(stem,"COM",3)||!strncmp(stem,"LPT",3))&&stem[3]>='0'&&stem[3]<='9')return 0;
    for(size_t i=0;i<n;i++){unsigned char c=(unsigned char)p[i]; if(c<32||strchr(":*?\"<>|",c))return 0;}
    return 1;
}
static int safe_rel(const char *s) {
    if(!s||!*s||*s=='/'||*s=='\\')return 0;
    const char *a=s; for(const char *p=s;;p++){if(*p=='/'||*p=='\\'||!*p){if(!component_ok(a,(size_t)(p-a)))return 0;if(!*p)return 1;a=p+1;}}
}
static int under(Path out,const wchar_t *base,const char *rel) {
    Path r; if(!safe_rel(rel)||!widen(rel,r))return fail("Unsafe metadata/archive path");
    for(wchar_t *p=r;*p;p++)if(*p==L'/')*p=L'\\';
    return join(out,base,r);
}
static int rootpath(Context *c,Path out,const char *f,...) {
    char rel[P]; va_list a;va_start(a,f);int r=vsnprintf(rel,sizeof rel,f,a);va_end(a);
    return r>=0&&r<(int)sizeof rel&&under(out,c->root,rel);
}
static int64_t filesize(const wchar_t *p) { WIN32_FILE_ATTRIBUTE_DATA a; if(!GetFileAttributesExW(p,GetFileExInfoStandard,&a)||(a.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return -1; return (int64_t)(((uint64_t)a.nFileSizeHigh<<32)|a.nFileSizeLow); }
static int random_suffix(Path out,const wchar_t *p,const wchar_t *tag) {
    unsigned char b[12]; if(BCryptGenRandom(NULL,b,sizeof b,BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return 0;
    wchar_t hex[25]; const wchar_t *alphabet=L"0123456789abcdef"; for(size_t i=0;i<sizeof b;i++){hex[2*i]=alphabet[b[i]>>4];hex[2*i+1]=alphabet[b[i]&15];}hex[24]=0;
    return wfmt(out,P,L"%ls.%ls.%ls",p,hex,tag);
}
static int hex_ok(const char *s,size_t n) { if(!s||strlen(s)!=n)return 0;for(size_t i=0;i<n;i++)if(!isxdigit((unsigned char)s[i]))return 0;return 1; }
static __declspec(noinline) int digest(const wchar_t *p,int sha256,char out[65]) {
    BCRYPT_ALG_HANDLE alg=NULL; BCRYPT_HASH_HANDLE hash=NULL; unsigned char *obj=NULL, buf[65536], result[32]; DWORD sz=0,got=0; int ok=0; FILE *f=NULL;
    if(BCryptOpenAlgorithmProvider(&alg,sha256?BCRYPT_SHA256_ALGORITHM:BCRYPT_SHA1_ALGORITHM,NULL,0)<0)goto done;
    if(BCryptGetProperty(alg,BCRYPT_OBJECT_LENGTH,(PUCHAR)&sz,sizeof sz,&got,0)<0||!sz)goto done;
    obj=malloc(sz); if(!obj||BCryptCreateHash(alg,&hash,obj,sz,NULL,0,0)<0)goto done;
    f=_wfopen(p,L"rb"); if(!f)goto done;
    size_t n; while((n=fread(buf,1,sizeof buf,f))>0)if(BCryptHashData(hash,buf,(ULONG)n,0)<0)goto done;
    if(ferror(f)||BCryptFinishHash(hash,result,sha256?32:20,0)<0)goto done;
    const char *hex="0123456789abcdef";int len=sha256?32:20;for(int i=0;i<len;i++){out[i*2]=hex[result[i]>>4];out[i*2+1]=hex[result[i]&15];}out[len*2]=0;ok=1;
 done: if(f)fclose(f);if(hash)BCryptDestroyHash(hash);free(obj);if(alg)BCryptCloseAlgorithmProvider(alg,0);return ok;
}
static int validfile(const wchar_t *p,const char *sha,int64_t size,int checkhash) {
    int64_t n=filesize(p);if(n<0||(size>=0&&n!=size))return 0;
    if(sha&&*sha&&checkhash){size_t len=strlen(sha);char h[65];return (len==40||len==64)&&hex_ok(sha,len)&&digest(p,len==64,h)&&!_stricmp(h,sha);}return 1;
}
static char *readtext(const wchar_t *p,size_t *size) {
    int64_t n=filesize(p);if(n<0||n>JSON_MAX)return NULL;FILE *f=_wfopen(p,L"rb");if(!f)return NULL;
    char *b=malloc((size_t)n+1);if(!b){fclose(f);return NULL;}size_t nr=fread(b,1,(size_t)n,f);int ok=nr==(size_t)n&&!ferror(f);fclose(f);if(!ok){free(b);return NULL;}b[n]=0;if(size)*size=(size_t)n;return b;
}
static int promote(const wchar_t *tmp,const wchar_t *p) { if(exists(p)&&!isfile(p))return failpath("Refusing to replace non-regular file",p);if(!MoveFileExW(tmp,p,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))return failpath("Cannot replace file (close Minecraft or check permissions)",p);return 1; }
static int save(const wchar_t *p,const char *text,size_t n) {
    size_t oldn;char *old=readtext(p,&oldn);if(old&&oldn==n&&!memcmp(old,text,n)){free(old);return 1;}free(old);
    Path tmp;if(!ensure_parent(p)||!random_suffix(tmp,p,L"tmp"))return 0;
    HANDLE f=CreateFileW(tmp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);if(f==INVALID_HANDLE_VALUE)return failpath("Cannot create temporary file",tmp);
    DWORD wrote=0;int ok=n<=MAXDWORD&&WriteFile(f,text,(DWORD)n,&wrote,NULL)&&wrote==n&&FlushFileBuffers(f);CloseHandle(f);
    if(ok)ok=promote(tmp,p);if(!ok)DeleteFileW(tmp);return ok;
}
static int copy_atomic(const wchar_t *src,const wchar_t *dst) {
    Path tmp;if(!isfile(src)||!ensure_parent(dst)||!random_suffix(tmp,dst,L"tmp"))return 0;
    int ok=CopyFileW(src,tmp,TRUE)&&promote(tmp,dst);if(!ok)DeleteFileW(tmp);return ok;
}
static int samehash(const wchar_t *a,const wchar_t *b) { char x[65],y[65];return digest(a,0,x)&&digest(b,0,y)&&!strcmp(x,y); }
/* WinHTTP uses the Windows trust store; redirects may not downgrade to HTTP. */
static __declspec(noinline) int download(Context *c,const char *url,const wchar_t *tmp) {
    Path u,host={0},resource;wchar_t path[P]={0},extra[P]={0};URL_COMPONENTS comp={0}; HINTERNET conn=NULL,req=NULL;HANDLE f=INVALID_HANDLE_VALUE;int ok=0;DWORD status=0,sz=sizeof status;
    if(!url||_strnicmp(url,"https://",8)||!widen(url,u))return fail("HTTPS URL required");
    comp.dwStructSize=sizeof comp;comp.lpszHostName=host;comp.dwHostNameLength=P;comp.lpszUrlPath=path;comp.dwUrlPathLength=P;comp.lpszExtraInfo=extra;comp.dwExtraInfoLength=P;
    comp.dwUserNameLength=(DWORD)-1;comp.dwPasswordLength=(DWORD)-1;
    if(!WinHttpCrackUrl(u,0,0,&comp)||comp.nScheme!=INTERNET_SCHEME_HTTPS||comp.dwUserNameLength||comp.dwPasswordLength)return fail("Invalid HTTPS URL");
    if(!wfmt(resource,P,L"%ls%ls",path[0]?path:L"/",extra))return 0;
    conn=WinHttpConnect(c->session,host,comp.nPort,0);if(!conn)goto done;
    req=WinHttpOpenRequest(conn,L"GET",resource,NULL,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE);if(!req)goto done;
    DWORD redir=WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;if(!WinHttpSetOption(req,WINHTTP_OPTION_REDIRECT_POLICY,&redir,sizeof redir))goto done;
    if(!WinHttpSendRequest(req,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)||!WinHttpReceiveResponse(req,NULL))goto done;
    if(!WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&sz,WINHTTP_NO_HEADER_INDEX)||status!=200){fprintf(stderr,"[INSTALL] HTTP %lu: %s\n",status,url);goto done;}
    f=CreateFileW(tmp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);if(f==INVALID_HANDLE_VALUE)goto done;
    uint64_t total=0;unsigned char buf[65536];DWORD n=0,wrote=0;
    for(;;){if(!WinHttpReadData(req,buf,sizeof buf,&n))goto done;if(!n)break;total+=n;if(total>DOWNLOAD_MAX||!WriteFile(f,buf,n,&wrote,NULL)||wrote!=n)goto done;}
    ok=FlushFileBuffers(f)!=0;
 done: if(!ok)fprintf(stderr,"[INSTALL] Download failed (%lu): %s\n",GetLastError(),url?url:"");if(f!=INVALID_HANDLE_VALUE)CloseHandle(f);if(req)WinHttpCloseHandle(req);if(conn)WinHttpCloseHandle(conn);return ok;
}
static int fetch(Context *c,const char *url,const wchar_t *p,const char *sha,int64_t size,int checkhash,int refresh) {
    if(!refresh&&validfile(p,sha,size,checkhash))return 1;
    if(!url||_strnicmp(url,"https://",8)||!ensure_parent(p))return failpath("Invalid download or destination",p);
    if(sha&&*sha&&!hex_ok(sha,strlen(sha)==64?64:40))return fail("Invalid expected digest");
    fprintf(stdout,"Downloading %ls\n",wcsrchr(p,L'\\')?wcsrchr(p,L'\\')+1:p);fflush(stdout);
    for(int i=0;i<3;i++){Path tmp;if(!random_suffix(tmp,p,L"part"))return 0;
        int ok=download(c,url,tmp)&&validfile(tmp,sha,size,1);if(ok){ok=promote(tmp,p);if(!ok)DeleteFileW(tmp);return ok;}
        DeleteFileW(tmp);if(i<2)Sleep((DWORD)(1000*(i+1)));
    }return failpath("Download/integrity check failed",p);
}
static J *readjson(const wchar_t *p) { size_t n;char *b=readtext(p,&n);if(!b)return NULL;const char *s=b;if(n>=3&&!memcmp(b,"\xef\xbb\xbf",3))s+=3;J *j=cJSON_ParseWithOpts(s,NULL,1);free(b);return j; }
static J *get(const J *j,const char *k) { return cJSON_GetObjectItemCaseSensitive(j,k); }
static const char *js(const J *j,const char *k) { J *v=get(j,k);return cJSON_IsString(v)?v->valuestring:NULL; }
static int64_t jsize(const J *j,const char *k) { J *v=get(j,k);if(!cJSON_IsNumber(v)||v->valuedouble<0||v->valuedouble>DOWNLOAD_MAX)return -1;return (int64_t)v->valuedouble; }
static int eq(const char *a,const char *b) { return a&&b&&!strcmp(a,b); }
static int jb(const J *j,const char *k) { return cJSON_IsTrue(get(j,k)); }
static int fetchobj(Context *c,const J *j,const wchar_t *p,int checkhash,int refresh) { return j&&hex_ok(js(j,"sha1"),40)&&fetch(c,js(j,"url"),p,js(j,"sha1"),jsize(j,"size"),checkhash,refresh); }
/* Legacy Mojang metadata uses Windows OS/arch rules. Unknown predicates are
 * rejected rather than enabling an incompatible native artifact. */
static int allowed(const J *lib) {
    J *rules=get(lib,"rules"),*r;if(!rules)return 1;int ok=0;
    EACH(r,rules){J *os=get(r,"os");const char *name=js(os,"name"),*arch=js(os,"arch"),*ver=js(os,"version");
        if(get(r,"features")||(name&&!eq(name,"windows"))||(arch&&!eq(arch,"x86_64")&&!eq(arch,"amd64")))continue;
        /* These 1.8.x manifests do not require version-regex evaluation. */
        if(ver&&*ver){fprintf(stderr,"[INSTALL] Skipping unsupported OS version rule: %s\n",ver);continue;}
        ok=eq(js(r,"action"),"allow");
    }return ok;
}
static int jarrel(const char *coord,char out[P]) {
    char b[P];if(!coord||strlen(coord)>=sizeof b)return 0;strcpy(b,coord);char *parts[4],*s=b;int n=0;
    while(s&&n<4){parts[n++]=s;char *sep=strchr(s,':');if(sep){*sep=0;s=sep+1;}else s=NULL;}
    if(s||n<3)return 0;for(int i=0;i<n;i++)if(!component_ok(parts[i],strlen(parts[i]))||strpbrk(parts[i],"/\\"))return 0;
    for(char *p=parts[0];*p;p++)if(*p=='.')*p='/';
    return n==4?fmt(out,P,"libraries/%s/%s/%s/%s-%s-%s.jar",parts[0],parts[1],parts[2],parts[1],parts[2],parts[3]):fmt(out,P,"libraries/%s/%s/%s/%s-%s.jar",parts[0],parts[1],parts[2],parts[1],parts[2]);
}
static int fetchjar(Context *c,const char *rel) { Path p;char url[P];return !strncmp(rel,"libraries/",10)&&rootpath(c,p,"%s",rel)&&fmt(url,P,"https://libraries.minecraft.net/%s",rel+10)&&fetch(c,url,p,NULL,-1,1,0); }
static int artifact(Context *c,const J *obj,const char *fallback,Path out) {
    const char *rel=js(obj,"path");return (rel?rootpath(c,out,"libraries/%s",rel):rootpath(c,out,"%s",fallback))&&fetchobj(c,obj,out,1,0);
}
/* ZIP operations use wide paths. Never extract links or traversal entries. */
static zip_t *openzip(const wchar_t *p) {
    zip_error_t e;zip_error_init(&e);zip_source_t *s=zip_source_win32w_create(p,0,-1,&e);zip_t *z=NULL;
    if(s){z=zip_open_from_source(s,ZIP_RDONLY,&e);if(!z)zip_source_free(s);}
    if(!z)fprintf(stderr,"[INSTALL] ZIP %ls: %s\n",p,zip_error_strerror(&e));zip_error_fini(&e);return z;
}
static int zip_regular(zip_t *z,zip_uint64_t i) {
    zip_uint8_t opsys=0;zip_uint32_t attr=0;if(zip_file_get_external_attributes(z,i,0,&opsys,&attr)<0)return 0;
    if(opsys==ZIP_OPSYS_UNIX){unsigned mode=(attr>>16)&0170000u;return mode==0||mode==0100000u||mode==0040000u;}return 1;
}
static __declspec(noinline) int extract_entry(zip_t *z,zip_uint64_t i,const zip_stat_t *st,const wchar_t *dst,int skip) {
    if(!zip_regular(z,i)||!(st->valid&ZIP_STAT_SIZE)||st->size>DOWNLOAD_MAX)return fail("Unsupported ZIP entry");
    if(skip&&validfile(dst,NULL,(int64_t)st->size,0))return 1;
    Path tmp;if(!ensure_parent(dst)||!random_suffix(tmp,dst,L"tmp"))return 0;
    zip_file_t *f=zip_fopen_index(z,i,0);if(!f)return 0;HANDLE out=CreateFileW(tmp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    int ok=out!=INVALID_HANDLE_VALUE;uint64_t total=0;unsigned char b[65536];
    while(ok){zip_int64_t n=zip_fread(f,b,sizeof b);if(n<0){ok=0;break;}if(!n)break;total+=(uint64_t)n;DWORD wrote;if(total>st->size||!WriteFile(out,b,(DWORD)n,&wrote,NULL)||wrote!=(DWORD)n)ok=0;}
    if(zip_fclose(f)<0)ok=0;if(out!=INVALID_HANDLE_VALUE){if(ok&&!FlushFileBuffers(out))ok=0;CloseHandle(out);}ok=ok&&total==st->size;if(ok)ok=promote(tmp,dst);if(!ok)DeleteFileW(tmp);return ok;
}
static int dllname(const char *s) { size_t n=strlen(s);if(n<5||_stricmp(s+n-4,".dll"))return 0;for(const unsigned char *p=(const unsigned char*)s;*p;p++)if(!isalnum(*p)&&*p!='_'&&*p!='.'&&*p!='-')return 0;return 1; }
static int extract_natives(const wchar_t *jar,const wchar_t *dir) {
    zip_t *z=openzip(jar);if(!z)return 0;int ok=1;zip_int64_t n=zip_get_num_entries(z,0);if(n<0)ok=0;
    for(zip_uint64_t i=0;ok&&i<(zip_uint64_t)n;i++){zip_stat_t st;zip_stat_init(&st);if(zip_stat_index(z,i,0,&st)<0){ok=0;break;}if(!st.name||!dllname(st.name))continue;Path dst;ok=under(dst,dir,st.name)&&extract_entry(z,i,&st,dst,1);}
    zip_discard(z);return ok;
}
static int remove_tree(const wchar_t *p) {
    DWORD a=GetFileAttributesW(p);if(a==INVALID_FILE_ATTRIBUTES)return 1;
    if(!(a&FILE_ATTRIBUTE_DIRECTORY)){SetFileAttributesW(p,FILE_ATTRIBUTE_NORMAL);return DeleteFileW(p)!=0;}
    if(a&FILE_ATTRIBUTE_REPARSE_POINT)return RemoveDirectoryW(p)!=0;
    Path spec,child;if(!join(spec,p,L"*"))return 0;WIN32_FIND_DATAW d;HANDLE h=FindFirstFileW(spec,&d);int ok=1;
    if(h!=INVALID_HANDLE_VALUE){do{if(!wcscmp(d.cFileName,L".")||!wcscmp(d.cFileName,L".."))continue;if(!join(child,p,d.cFileName)||!remove_tree(child))ok=0;}while(FindNextFileW(h,&d));FindClose(h);}
    return RemoveDirectoryW(p)&&ok;
}
static int extract_jdk(const wchar_t *archive,const wchar_t *stage,Path home) {
    zip_t *z=openzip(archive);if(!z)return 0;int ok=1,count=0;uint64_t total=0;zip_int64_t n=zip_get_num_entries(z,0);
    if(n<0||n>100000)ok=0;
    for(zip_uint64_t i=0;ok&&i<(zip_uint64_t)n;i++){
        zip_stat_t st;zip_stat_init(&st);if(zip_stat_index(z,i,0,&st)<0||!st.name||!zip_regular(z,i)){ok=0;break;}
        size_t len=strlen(st.name);if(!len||len>=P){ok=0;break;}char name[P];strcpy(name,st.name);int dir=name[len-1]=='/';if(dir)name[--len]=0;
        Path dst;if(!under(dst,stage,name)){ok=0;break;}
        if(dir){ok=mkdirs(dst);continue;}
        if(!(st.valid&ZIP_STAT_SIZE)||st.size>DOWNLOAD_MAX-total){ok=0;break;}total+=st.size;if(!extract_entry(z,i,&st,dst,0)){ok=0;break;}
        if(len>=14&&!_stricmp(name+len-14,"/bin/javac.exe")){Path bin,jdk;if(!parent(dst,bin)||!parent(bin,jdk)){ok=0;break;}if(count++==0)wcscpy(home,jdk);}
    }
    zip_discard(z);return ok&&count==1;
}
/* Java discovery. External installations are checked without executing them.
 * A managed JDK may be probed if release metadata is missing. */
static int pe64(const wchar_t *p) {
    FILE *f=_wfopen(p,L"rb");if(!f)return 0;unsigned char b[64],sig[6];int ok=0;
    if(fread(b,1,sizeof b,f)==sizeof b&&b[0]=='M'&&b[1]=='Z'){
        uint32_t off=(uint32_t)b[60]|((uint32_t)b[61]<<8)|((uint32_t)b[62]<<16)|((uint32_t)b[63]<<24);
        if(off>=64&&off<=INT_MAX&&_fseeki64(f,off,SEEK_SET)==0&&fread(sig,1,sizeof sig,f)==sizeof sig)
            ok=!memcmp(sig,"PE\0\0",4)&&sig[4]==0x64&&sig[5]==0x86;
    }fclose(f);return ok;
}
static int java_paths(const wchar_t *candidate,Path console,Path home) {
    Path bin;const wchar_t *leaf=wcsrchr(candidate,L'\\');if(!leaf||_wcsicmp(leaf+1,L"javaw.exe")||!isfile(candidate)||!pe64(candidate)||!parent(candidate,bin)||!join(console,bin,L"java.exe")||!pe64(console)||!parent(bin,home))return 0;
    return 1;
}
static int release8(const wchar_t *p) {
    char *s=readtext(p,NULL);if(!s)return 0;int ok=0;const char *key="JAVA_VERSION=\"1.8.0";size_t k=strlen(key);
    for(char *a=s;*a;){if(!strncmp(a,key,k)&&(a[k]=='"'||a[k]=='_'||a[k]=='+'||a[k]=='.'||a[k]=='-')){char *q=strchr(a+k,'"');char *nl=strchr(a,'\n');if(q&&(!nl||q<nl)){ok=1;break;}}char *nl=strchr(a,'\n');if(!nl)break;a=nl+1;}
    free(s);return ok;
}
static int isjava8(const wchar_t *candidate) {
    Path console,home,release,up;if(!java_paths(candidate,console,home)||!join(release,home,L"release"))return 0;
    if(!isfile(release)){if(!parent(home,up)||!join(release,up,L"release"))return 0;}return release8(release);
}
/* Create a child environment without JVM injection variables for probes/patcher. */
static wchar_t *clean_env(void) {
    LPWCH env=GetEnvironmentStringsW();if(!env)return NULL;size_t n=1;for(wchar_t *p=env;*p;p+=wcslen(p)+1)n+=wcslen(p)+1;
    wchar_t *out=calloc(n+1,sizeof(wchar_t));if(out){wchar_t *d=out;for(wchar_t *p=env;*p;p+=wcslen(p)+1){if(!_wcsnicmp(p,L"JAVA_TOOL_OPTIONS=",18)||!_wcsnicmp(p,L"_JAVA_OPTIONS=",14)||!_wcsnicmp(p,L"JDK_JAVA_OPTIONS=",17))continue;size_t l=wcslen(p)+1;memcpy(d,p,l*sizeof(wchar_t));d+=l;}}
    FreeEnvironmentStringsW(env);return out;
}
/* Windows argument quoting; paths with embedded quotes are rejected upstream. */
static int run_java(const wchar_t *exe,const wchar_t *args,const wchar_t *capture,DWORD timeout) {
    wchar_t *cmd=calloc(32768,sizeof(wchar_t));wchar_t *env=clean_env();if(!cmd||!env){free(cmd);free(env);return 0;}
    if(!wfmt(cmd,32768,L"\"%ls\" %ls",exe,args)){free(cmd);free(env);return 0;}
    STARTUPINFOW si={0};PROCESS_INFORMATION pi={0};si.cb=sizeof si;HANDLE out=INVALID_HANDLE_VALUE,in=INVALID_HANDLE_VALUE;int ok=0;
    if(capture){SECURITY_ATTRIBUTES sa={sizeof sa,NULL,TRUE};out=CreateFileW(capture,GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);in=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);if(out==INVALID_HANDLE_VALUE||in==INVALID_HANDLE_VALUE)goto done;si.dwFlags=STARTF_USESTDHANDLES;si.hStdOutput=out;si.hStdError=out;si.hStdInput=in;}
    if(!CreateProcessW(exe,cmd,NULL,NULL,capture!=NULL,CREATE_UNICODE_ENVIRONMENT|(capture?CREATE_NO_WINDOW:0),env,NULL,&si,&pi))goto done;
    CloseHandle(pi.hThread);DWORD wait=WaitForSingleObject(pi.hProcess,timeout);if(wait!=WAIT_OBJECT_0){TerminateProcess(pi.hProcess,1);WaitForSingleObject(pi.hProcess,5000);}else{DWORD code=1;ok=GetExitCodeProcess(pi.hProcess,&code)&&code==0;}CloseHandle(pi.hProcess);
 done: if(out!=INVALID_HANDLE_VALUE)CloseHandle(out);if(in!=INVALID_HANDLE_VALUE)CloseHandle(in);free(cmd);free(env);return ok;
}
static int property_equals(const char *s,const char *key,const char *value,int prefix) {
    size_t n=strlen(key),v=strlen(value);while(*s){while(*s==' '||*s=='\t')s++;if(!strncmp(s,key,n)){const char *p=s+n;while(*p==' '||*p=='\t')p++;if(*p=='='){p++;while(*p==' '||*p=='\t')p++;if(!strncmp(p,value,v)&&(prefix?p[v]=='_'||p[v]=='+'||p[v]=='-'||p[v]=='.'||p[v]=='\r'||p[v]=='\n'||!p[v]:p[v]=='\r'||p[v]=='\n'||!p[v]))return 1;}}const char *next=strchr(s,'\n');if(!next)break;s=next+1;}return 0;
}
static int probe_managed(Context *c,const wchar_t *candidate) {
    Path console,home,javac,cached,log;if(!java_paths(candidate,console,home)||!join(javac,home,L"bin\\javac.exe")||!pe64(javac)||!rootpath(c,cached,"zlauncher-cache/java-probe")||!ensure_parent(cached)||!random_suffix(log,cached,L"tmp"))return 0;
    int ok=run_java(console,L"-XshowSettings:properties -version",log,30000);char *s=ok?readtext(log,NULL):NULL;ok=s&&property_equals(s,"java.version","1.8.0",1)&&property_equals(s,"sun.arch.data.model","64",0);free(s);DeleteFileW(log);return ok;
}
static int java_at(const wchar_t *home,Path out) { Path p;return home&&*home&&join(p,home,L"bin\\javaw.exe")&&isjava8(p)&&(wcscpy(out,p),1); }
static int path_search(Path out) {
    DWORD n=GetEnvironmentVariableW(L"PATH",NULL,0);if(!n||n>1048576)return 0;wchar_t *v=calloc(n,sizeof(wchar_t));if(!v)return 0;
    if(!GetEnvironmentVariableW(L"PATH",v,n)){free(v);return 0;}int ok=0;wchar_t *p=v;
    while(p&&!ok){wchar_t *next=wcschr(p,L';');if(next)*next++=0;size_t len=wcslen(p);if(len>=2&&p[0]==L'"'&&p[len-1]==L'"'){p[len-1]=0;p++;}if((wcslen(p)>2&&p[1]==L':'&&(p[2]==L'\\'||p[2]==L'/'))||(p[0]==L'\\'&&p[1]==L'\\')){Path candidate;if(join(candidate,p,L"javaw.exe")&&isjava8(candidate)){wcscpy(out,candidate);ok=1;}}p=next;}
    free(v);return ok;
}
static int vendor_search(Path out) {
    static const wchar_t *bases[]={L"ProgramFiles",L"LOCALAPPDATA"};static const wchar_t *vendors[]={L"Eclipse Adoptium",L"Java",L"Microsoft",L"Amazon Corretto",L"Zulu",L"BellSoft"};
    for(size_t i=0;i<sizeof bases/sizeof *bases;i++){Path base;DWORD n=GetEnvironmentVariableW(bases[i],base,P);if(!n||n>=P)continue;
        for(size_t j=0;j<sizeof vendors/sizeof *vendors;j++){Path dir,pattern;if(!join(dir,base,vendors[j])||!join(pattern,dir,L"*"))continue;WIN32_FIND_DATAW d;HANDLE h=FindFirstFileW(pattern,&d);if(h==INVALID_HANDLE_VALUE)continue;int ok=0;
            do{Path home;if((d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(d.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&wcscmp(d.cFileName,L".")&&wcscmp(d.cFileName,L"..")&&join(home,dir,d.cFileName)&&java_at(home,out)){ok=1;break;}}while(FindNextFileW(h,&d));FindClose(h);if(ok)return 1;
        }
    }return 0;
}
static int registry_search(Path out) {
    static const wchar_t *keys[]={L"SOFTWARE\\JavaSoft\\Java Runtime Environment",L"SOFTWARE\\JavaSoft\\Java Development Kit",L"SOFTWARE\\JavaSoft\\JDK",L"SOFTWARE\\JavaSoft\\JRE"};
    for(size_t i=0;i<sizeof keys/sizeof *keys;i++){HKEY k;if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,keys[i],0,KEY_READ|KEY_WOW64_64KEY,&k)!=ERROR_SUCCESS)continue;int ok=0;
        for(DWORD j=0;;j++){Path name,home;DWORD n=P;LONG r=RegEnumKeyExW(k,j,name,&n,NULL,NULL,NULL,NULL);if(r==ERROR_NO_MORE_ITEMS)break;if(r==ERROR_MORE_DATA)continue;if(r!=ERROR_SUCCESS)break;DWORD bytes=sizeof home,type=0;if(RegGetValueW(k,name,L"JavaHome",RRF_RT_REG_SZ,&type,home,&bytes)==ERROR_SUCCESS&&java_at(home,out)){ok=1;break;}}RegCloseKey(k);if(ok)return 1;
    }return 0;
}
static __declspec(noinline) int install_jdk(Context *c,const wchar_t *target,const wchar_t *managed) {
    Path meta,archive,stage,home,candidate;J *list=NULL;int ok=0,stage_created=0;
    const char *api="https://api.adoptium.net/v3/assets/latest/8/hotspot?architecture=x64&image_type=jdk&os=windows&vendor=eclipse";
    if(exists(target))return failpath("Incomplete managed JDK; rename it and retry",target);
    puts("Compatible Java 8 not found. Installing Eclipse Temurin JDK 8 x64...");
    if(!rootpath(c,meta,"zlauncher-cache/adoptium-java8.json")||!fetch(c,api,meta,NULL,-1,1,1)||(list=readjson(meta))==NULL)goto done;
    J *item,*pkg=NULL;EACH(item,list){J *b=get(item,"binary"),*p=get(b,"package");const char *name=js(p,"name");size_t n=name?strlen(name):0;if(n>4&&!_stricmp(name+n-4,".zip")&&eq(js(b,"architecture"),"x64")&&eq(js(b,"image_type"),"jdk")){pkg=p;break;}}
    const char *sha=js(pkg,"checksum"),*url=js(pkg,"link");int64_t sz=jsize(pkg,"size");
    if(!hex_ok(sha,64)||!url||_strnicmp(url,"https://",8)||sz<=0){fail("Invalid Adoptium package metadata");goto done;}
    if(!rootpath(c,archive,"zlauncher-cache/temurin8-%s.zip",sha)||!fetch(c,url,archive,sha,sz,1,0))goto done;
    if(!random_suffix(stage,target,L"stage")||!CreateDirectoryW(stage,NULL))goto done;stage_created=1;
    if(!extract_jdk(archive,stage,home)||!join(candidate,home,L"bin\\javaw.exe")||!probe_managed(c,candidate)){fail("Extracted JDK did not pass Java 8 x64 verification");goto done;}
    if(!MoveFileExW(home,target,MOVEFILE_WRITE_THROUGH)){failpath("Cannot install managed JDK",target);goto done;}
    ok=isfile(managed);if(ok)puts("Eclipse Temurin JDK 8 installed.");
 done: if(stage_created&&!remove_tree(stage))failpath("Could not fully remove JDK staging directory",stage);cJSON_Delete(list);return ok;
}
static __declspec(noinline) int resolve_java(Context *c,const char *java) {
    Path target,managed,selected,env,pathfile;char selected_utf8[P*4];
    if(!rootpath(c,target,"zlauncher-cache/temurin8-x64")||!join(managed,target,L"bin\\javaw.exe"))return 0;
    if(java&&*java&&!eq(java,"auto")){
        if(!fullpath(java,selected)||(!isjava8(selected)&&(_wcsicmp(selected,managed)||!probe_managed(c,selected))))return fail("ZLAUNCHER_JAVA must point to compatible x64 Java 8 javaw.exe");
    }else if(isjava8(managed)||probe_managed(c,managed)){wcscpy(selected,managed);}
    else {DWORD n=GetEnvironmentVariableW(L"JAVA_HOME",env,P);if(!((n&&n<P&&java_at(env,selected))||path_search(selected)||vendor_search(selected)||registry_search(selected))){if(!install_jdk(c,target,managed))return 0;wcscpy(selected,managed);}}
    if(!rootpath(c,pathfile,"zlauncher-cache/java8-path.txt")||!utf8(selected,selected_utf8,sizeof selected_utf8)||!save(pathfile,selected_utf8,strlen(selected_utf8)))return 0;
    printf("Selected Java: %ls\n",selected);return 1;
}
/* Download and extract vanilla libraries and native DLLs. */
static __declspec(noinline) int install_libraries(Context *c,const J *m,const wchar_t *native_dir,int optifine) {
    J *lib;EACH(lib,get(m,"libraries")){
        if(!allowed(lib))continue;const char *coord=js(lib,"name");char rel[P];if(!jarrel(coord,rel))return fail("Invalid Maven coordinate");Path jar;
        J *downloads=get(lib,"downloads"),*art=get(downloads,"artifact"),*natives=get(lib,"natives");
        if(art){if(!artifact(c,art,rel,jar))return 0;}
        else if(!natives){if(optifine&&coord&&!strncmp(coord,"optifine:",9)){if(!rootpath(c,jar,"%s",rel)||!isfile(jar))return fail("Missing OptiFine library");}else if(!fetchjar(c,rel))return 0;}
        const char *win=js(natives,"windows");if(win){char key[P];const char *arch=strstr(win,"${arch}");if(arch){if(!fmt(key,sizeof key,"%.*s64%s",(int)(arch-win),win,arch+7))return 0;}else if(!fmt(key,sizeof key,"%s",win))return 0;
            J *d=get(get(downloads,"classifiers"),key);if(!d)return fail("Missing Windows native classifier");if(!artifact(c,d,"",jar)||!extract_natives(jar,native_dir))return 0;}
    }return 1;
}
static __declspec(noinline) int install_assets(Context *c,const J *m) {
    J *ai=get(m,"assetIndex"),*index=NULL;const char *id=js(ai,"id");Path idx;int ok=0;
    if(!id||!rootpath(c,idx,"assets/indexes/%s.json",id)||!fetchobj(c,ai,idx,1,0)||(index=readjson(idx))==NULL)goto done;
    J *objects=get(index,"objects"),*o;if(!cJSON_IsObject(objects))goto done;int v=jb(index,"virtual"),r=jb(index,"map_to_resources");
    EACH(o,objects){const char *hash=js(o,"hash");int64_t n=jsize(o,"size");if(!hex_ok(hash,40)||n<0){fail("Invalid asset metadata");goto done;}char rel[44],url[128];Path obj,dst;
        if(!fmt(rel,sizeof rel,"%.2s/%s",hash,hash)||!fmt(url,sizeof url,"https://resources.download.minecraft.net/%s",rel)||!rootpath(c,obj,"assets/objects/%s",rel)||!fetch(c,url,obj,hash,n,0,0))goto done;
        if(v||r){if(!(v?rootpath(c,dst,"assets/virtual/%s/%s",id,o->string):rootpath(c,dst,"resources/%s",o->string)))goto done;if(!validfile(dst,hash,n,0)&&!copy_atomic(obj,dst))goto done;}
    }ok=1;
 done:cJSON_Delete(index);return ok;
}
static __declspec(noinline) int install_logging(Context *c,const J *m,const char *base) {
    J *client=get(get(m,"logging"),"client"),*d=get(client,"file");const char *id=js(d,"id"),*arg=js(client,"argument");Path log,path;char utf[P*4],out[P*4+256];
    if(!id||!arg||!strstr(arg,"${path}")||!rootpath(c,log,"assets/log_configs/%s",id)||!fetchobj(c,d,log,1,0)||!rootpath(c,path,"versions/%s/zlauncher-logarg.txt",base)||!utf8(log,utf,sizeof utf))return fail("Missing official legacy logging mitigation; refusing to launch");
    const char *sub=strstr(arg,"${path}");if(!fmt(out,sizeof out,"%.*s%s%s",(int)(sub-arg),arg,utf,sub+7))return 0;return save(path,out,strlen(out));
}
/* OptiFine is distributed by its official site, not an unofficial mirror.
 * It does not supply a pinned hash in the source PS1; validate ZIP structure. */
static int optifine_link(Context *c,const char *file,char out[P]) {
    Path page;char url[512];if(!rootpath(c,page,"zlauncher-cache/optifine-mirror.html")||!fmt(url,sizeof url,"https://optifine.net/adloadx?f=%s",file)||!fetch(c,url,page,NULL,-1,1,1))return 0;
    char *s=readtext(page,NULL);if(!s)return 0;int ok=0;char *p=s;
    while((p=strstr(p,"downloadx?"))!=NULL){char *q=p;while(*q&&*q!='\''&&*q!='\"'&&*q!='<'&&*q!='>'&&!isspace((unsigned char)*q))q++;size_t len=(size_t)(q-p);if(len>=P-32){p=q;continue;}
        char decoded[P];size_t n=0;for(char *x=p;x<q;){if(q-x>=5&&!memcmp(x,"&amp;",5)){decoded[n++]='&';x+=5;}else decoded[n++]=*x++;}decoded[n]=0;
        const char *query=strchr(decoded,'?');if(query){for(const char *a=query+1;*a;){const char *end=strchr(a,'&');size_t z=end?(size_t)(end-a):strlen(a);if(z==strlen(file)+2&&!strncmp(a,"f=",2)&&!memcmp(a+2,file,z-2)){ok=fmt(out,P,"https://optifine.net/%s",decoded);break;}if(!end)break;a=end+1;}}
        if(ok)break;p=q;
    }free(s);if(!ok)fail("OptiFine mirror link unavailable; place official installer JAR in zlauncher-cache");return ok;
}
static int inspect_of(const wchar_t *p,int *delta,int *patch) {
    zip_t *z=openzip(p);if(!z)return 0;int ok=zip_name_locate(z,"optifine/OptiFineTweaker.class",0)>=0;*patch=zip_name_locate(z,"optifine/Patcher.class",0)>=0;*delta=0;zip_int64_t n=zip_get_num_entries(z,0);
    for(zip_uint64_t i=0;n>=0&&i<(zip_uint64_t)n;i++){const char *name=zip_get_name(z,i,0);if(name&&!strncmp(name,"patch/",6)&&name[strlen(name)-1]!='/'){*delta=1;break;}}
    zip_discard(z);return ok;
}
static __declspec(noinline) int install_optifine(Context *c,const char *version,const char *base,const char *of,const wchar_t *java,const wchar_t *client,const wchar_t *native_dir) {
    Path profile,jar,installer,tmp,bin,console;char coord[128],rel[P],file[128],url[P];J *j=NULL;int ok=0;
    if(!fmt(coord,sizeof coord,"optifine:OptiFine:%s_HD_U_%s",base,of)||!jarrel(coord,rel)||!rootpath(c,jar,"%s",rel)||!rootpath(c,profile,"versions/%s/%s.json",version,version))return 0;
    if(!isfile(profile)||!isfile(jar)){
        if(!fmt(file,sizeof file,"OptiFine_%s_HD_U_%s.jar",base,of)||!rootpath(c,installer,"zlauncher-cache/%s",file))return 0;
        if(!isfile(installer)&&(!optifine_link(c,file,url)||!fetch(c,url,installer,NULL,-1,1,0)))return 0;
        int delta,patch;if(!inspect_of(installer,&delta,&patch))return fail("Unexpected OptiFine archive (missing tweaker)");
        if(delta){if(!patch||!parent(java,bin)||!join(console,bin,L"java.exe")||!pe64(console)||!ensure_parent(jar)||!random_suffix(tmp,jar,L"tmp"))return fail("OptiFine patcher unavailable");
            wchar_t *args=calloc(32768,sizeof(wchar_t));if(!args)return 0;
            int ready=wfmt(args,32768,L"-cp \"%ls\" optifine.Patcher \"%ls\" \"%ls\" \"%ls\"",installer,client,installer,tmp)&&run_java(console,args,NULL,120000);free(args);
            int d,p;if(!ready||!inspect_of(tmp,&d,&p)||!promote(tmp,jar)){DeleteFileW(tmp);return fail("OptiFine patcher failed");}
        }else if(!copy_atomic(installer,jar))return 0;
        const char *lw="net.minecraft:launchwrapper:1.12",*asm="org.ow2.asm:asm-all:5.0.3";
        if(!jarrel(lw,rel)||!fetchjar(c,rel)||!jarrel(asm,rel)||!fetchjar(c,rel))return 0;
        char json[1024];if(!fmt(json,sizeof json,"{\"id\":\"%s\",\"inheritsFrom\":\"%s\",\"mainClass\":\"net.minecraft.launchwrapper.Launch\",\"libraries\":[{\"name\":\"%s\"},{\"name\":\"%s\"},{\"name\":\"%s\"}]}",version,base,coord,lw,asm)||!save(profile,json,strlen(json)))return 0;
    }
    j=readjson(profile);if(j&&eq(js(j,"id"),version)&&eq(js(j,"inheritsFrom"),base)&&eq(js(j,"mainClass"),"net.minecraft.launchwrapper.Launch"))ok=install_libraries(c,j,native_dir,1);cJSON_Delete(j);return ok;
}
/* Keep unrelated controls/settings. The current installer intentionally
 * reapplies the selected preset at launch; preset 0 only sets the resolution. */
typedef struct { const char *key; const char *value[3]; } Setting;
static const Setting vanilla_settings[]={
    {"renderDistance",{"4","6","8"}}, {"maxFps",{"40","120","260"}},
    {"fancyGraphics",{"false","false","true"}}, {"ao",{"0","1","2"}},
    {"mipmapLevels",{"0","0","2"}}, {"particles",{"2","1","0"}},
    {"renderClouds",{"false","false","fast"}}, {"enableVsync",{"false","false","false"}},
    {"useVbo",{"true","true","true"}}, {"fboEnable",{"true","true","true"}},
    {"entityShadows",{"false","false","true"}}, {"advancedOpengl",{"false","false","false"}}
};
static const Setting optifine_settings[]={
    {"ofFastRender",{"true","true","false"}}, {"ofFastMath",{"true","true","true"}},
    {"ofSmoothFps",{"true","false","false"}}, {"ofRenderRegions",{"true","false","false"}},
    {"ofAaLevel",{"0","0","0"}}, {"ofAfLevel",{"1","1","1"}}, {"ofClouds",{"3","3","1"}},
    {"ofSky",{"false","true","true"}}, {"ofStars",{"false","true","true"}},
    {"ofSunMoon",{"false","true","true"}}, {"ofLazyChunkLoading",{"true","false","false"}},
    {"ofSmartAnimations",{"true","true","false"}}, {"ofWeather",{"false","true","true"}},
    {"ofCustomSky",{"false","true","true"}}, {"ofCustomColors",{"false","true","true"}},
    {"ofCustomItems",{"false","true","true"}}, {"ofAnimatedWater",{"2","0","0"}},
    {"ofAnimatedLava",{"2","0","0"}}, {"ofAnimatedTerrain",{"false","true","true"}},
    {"ofAnimatedTextures",{"false","true","true"}}, {"ofBetterGrass",{"3","3","2"}},
    {"ofConnectedTextures",{"3","3","2"}}, {"ofDynamicLights",{"3","3","3"}},
    {"ofTranslucentBlocks",{"1","1","0"}}
};
typedef struct { const char *key,*value; } KeyValue;
static int merge_options(const wchar_t *path,const KeyValue *kv,size_t count) {
    size_t oldn=0;char *old=readtext(path,&oldn);if(!old&&exists(path))return failpath("Cannot read options file",path);
    size_t cap=oldn+count;for(size_t i=0;i<count;i++)cap+=strlen(kv[i].key)+strlen(kv[i].value)+3;
    char *out=malloc(cap+2);if(!out){free(old);return 0;}size_t used=0;
    if(old){const char *p=old,*end=old+oldn;if(oldn>=3&&!memcmp(p,"\xef\xbb\xbf",3))p+=3;
        while(p<end){const char *e=memchr(p,'\n',(size_t)(end-p));if(!e)e=end;const char *lineend=e;if(lineend>p&&lineend[-1]=='\r')lineend--;const char *colon=memchr(p,':',(size_t)(lineend-p));size_t k=colon?(size_t)(colon-p):(size_t)(lineend-p);int replace=0;
            for(size_t j=0;j<count;j++){if(strlen(kv[j].key)==k&&!memcmp(p,kv[j].key,k)){replace=1;break;}}
            if(!replace){size_t n=(size_t)(lineend-p);memcpy(out+used,p,n);used+=n;out[used++]='\n';}p=e<end?e+1:end;
        }
    }
    for(size_t j=0;j<count;j++){int n=snprintf(out+used,cap+2-used,"%s:%s\n",kv[j].key,kv[j].value);if(n<0||(size_t)n>=cap+2-used){free(old);free(out);return 0;}used+=(size_t)n;}
    int ok=save(path,out,used);free(old);free(out);return ok;
}
static __declspec(noinline) int graphics(Context *c,int of) {
    wchar_t res[32]={0},preset[8]={0};DWORD nr=GetEnvironmentVariableW(L"ZL_RESOLUTION",res,32),np=GetEnvironmentVariableW(L"ZL_GRAPHICS_PRESET",preset,8);if(nr>=32)res[0]=0;if(np>=8)preset[0]=0;
    int small=!wcscmp(res,L"640x480"),level=0;if(wcslen(preset)==1&&preset[0]>=L'1'&&preset[0]<=L'3')level=preset[0]-L'0';
    KeyValue v[3+sizeof vanilla_settings/sizeof *vanilla_settings];size_t n=0;
    v[n++]=(KeyValue){"overrideWidth",small?"640":"800"};v[n++]=(KeyValue){"overrideHeight",small?"480":"600"};v[n++]=(KeyValue){"fullscreen","false"};
    Path p;if(level){for(size_t i=0;i<sizeof vanilla_settings/sizeof *vanilla_settings;i++){v[n].key=vanilla_settings[i].key;v[n++].value=vanilla_settings[i].value[level-1];}
        if(of){KeyValue o[sizeof optifine_settings/sizeof *optifine_settings];size_t m=sizeof o/sizeof *o;for(size_t i=0;i<m;i++){o[i].key=optifine_settings[i].key;o[i].value=optifine_settings[i].value[level-1];}if(!rootpath(c,p,"optionsof.txt")||!merge_options(p,o,m))return 0;}
    }
    if(!rootpath(c,p,"options.txt")||!merge_options(p,v,n))return 0;
    if(level)printf("Graphics preset %d, %s\n",level,small?"640x480":"800x600");return 1;
}
static int install_agent(Context *c) {
    Path exe,dir,src,dst;DWORD n=GetModuleFileNameW(NULL,exe,P);
    if(!n||n>=P||!parent(exe,dir)||!join(src,dir,L"window-lock.jar")||!isfile(src))return fail("Missing window-lock.jar beside launcher");
    return rootpath(c,dst,"zlauncher-cache/window-lock.jar")&&((isfile(dst)&&samehash(src,dst))||copy_atomic(src,dst));
}
static int valid_meta(const J *m,const char *base) { return m&&eq(js(m,"id"),base)&&get(get(get(m,"logging"),"client"),"file")&&get(get(m,"downloads"),"client"); }
static __declspec(noinline) int install_game(Context *c,const char *version,const char *java) {
    const char *base=NULL,*of=NULL;if(eq(version,"1.8.8"))base="1.8.8";else if(eq(version,"1.8.9"))base="1.8.9";
    else if(eq(version,"1.8.8-OptiFine_HD_U_I7")){base="1.8.8";of="I7";}else if(eq(version,"1.8.9-OptiFine_HD_U_M5")){base="1.8.9";of="M5";}else return fail("Supported versions: 1.8.8, 1.8.9 and their OptiFine profiles");
    Path meta,manifest,client,native_dir,javapath;J *m=NULL,*list=NULL;int ok=0;
    stage("Game: checking Java path");
    if(!fullpath(java,javapath)||!isfile(javapath))return fail("Java installation not found");
    stage("Game: Java path verified; constructing metadata paths");
    if(!rootpath(c,meta,"versions/%s/%s.json",base,base)||!rootpath(c,manifest,"zlauncher-cache/version_manifest_v2.json"))goto done;
    stage("Game: reading version metadata");
    m=readjson(meta);if(!valid_meta(m,base)){
        cJSON_Delete(m);m=NULL;
        if(!fetch(c,"https://piston-meta.mojang.com/mc/game/version_manifest_v2.json",manifest,NULL,-1,1,1)||(list=readjson(manifest))==NULL)goto done;
        J *e,*entry=NULL;EACH(e,get(list,"versions")){if(eq(js(e,"id"),base)){entry=e;break;}}
        if(!entry||!hex_ok(js(entry,"sha1"),40)||!fetchobj(c,entry,meta,1,1)||(m=readjson(meta))==NULL)goto done;
    }
    if(!valid_meta(m,base)){fail("Invalid vanilla metadata");goto done;}
    stage("Game: verifying client JAR");
    if(!rootpath(c,client,"versions/%s/%s.jar",base,base)||!fetchobj(c,get(get(m,"downloads"),"client"),client,1,0)||!rootpath(c,native_dir,"versions/%s/natives",base)||!mkdirs(native_dir))goto done;
    stage("Game: checking libraries and natives");
    if(!install_libraries(c,m,native_dir,0))goto done;
    stage("Game: checking assets");
    if(!install_assets(c,m))goto done;
    stage("Game: checking logging configuration");
    if(!install_logging(c,m,base))goto done;
    if(of){stage("Game: checking OptiFine");if(!install_optifine(c,version,base,of,javapath,client,native_dir))goto done;}
    stage("Game: checking window-lock agent");
    if(!install_agent(c))goto done;
    stage("Game: applying graphics preset");
    if(!graphics(c,of!=NULL))goto done;
    puts("Minecraft files ready.");ok=1;
 done: cJSON_Delete(m);cJSON_Delete(list);return ok;
}
/* Existing Goose/C ABI: synchronous, return 1 on success, 0 on failure. */
__declspec(dllexport) int32_t __cdecl zl_install(const uint8_t *root,const uint8_t *java,const uint8_t *version) {
    stage("Native installer entered");
    if(!root||!*root||!java||!version||!*version)return fail("Invalid installer arguments");
    if(eq((const char*)version,"mesa3d"))return fail("Automatic Mesa installation remains disabled; use a separately verified driver. Do not restore Defender-quarantined archives.");
    if(sizeof(void*)!=8)return fail("This installer requires Windows x64");
    Context *c=calloc(1,sizeof *c);if(!c)return 0;int ok=0;
    stage("Native installer: checking root directory");
    if(!fullpath((const char*)root,c->root)||!mkdirs(c->root)){fail("Cannot create Minecraft root");goto done;}
    stage("Native installer: opening WinHTTP");
    c->session=WinHttpOpen(L"Zlauncher-native/1.0.0",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!c->session){fail("Cannot open WinHTTP session");goto done;}
    DWORD tls=WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
    if(!WinHttpSetOption(c->session,WINHTTP_OPTION_SECURE_PROTOCOLS,&tls,sizeof tls)||!WinHttpSetTimeouts(c->session,15000,15000,30000,120000)){fail("Cannot configure secure HTTP session");goto done;}
    stage("Native installer: dispatching operation");
    ok=eq((const char*)version,"java8")?resolve_java(c,(const char*)java):install_game(c,(const char*)version,(const char*)java);
 done: if(c->session)WinHttpCloseHandle(c->session);free(c);if(!ok)fail("Setup failed; see the preceding error");fflush(stdout);fflush(stderr);return ok?1:0;
}
