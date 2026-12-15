"""Host test of the actual request dispatcher with fake IDF/NVS and deterministic crypto."""
import tempfile,subprocess,pathlib,ctypes
p=pathlib.Path("work/sq1779/components/wifi-manager")
code=(p/"admin.h").read_text()
assert "httpd_register_uri_handler(" not in (p/"wifi_manager_http_server.c").read_text()
with tempfile.TemporaryDirectory() as t:
 f=pathlib.Path(t)/"check.c"
 f.write_text(r'''
typedef unsigned char bool;
typedef long long int64_t;
typedef __SIZE_TYPE__ size_t;
#define true 1
#define false 0
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NVS_NOT_FOUND 2
#define NVS_READWRITE 1
#define HTTP_GET 0
#define MBEDTLS_MD_SHA256 0
typedef int nvs_handle_t,esp_err_t,mbedtls_md_context_t;
typedef struct {char *uri;int method;void *user_ctx;size_t content_len;} httpd_req_t;
typedef struct {void *user_ctx;int (*handler)(httpd_req_t*);} httpd_uri_t;
extern size_t strlen(const char*),strcspn(const char*,const char*);
extern char *strchr(const char*,int),*strpbrk(const char*,const char*),*strcpy(char*,const char*);
extern int strcmp(const char*,const char*),strncmp(const char*,const char*,size_t),sprintf(char*,const char*,...),snprintf(char*,size_t,const char*,...);
extern void *memcpy(void*,const void*,size_t),*memset(void*,int,size_t);
static unsigned char disk[48];
static int missing=1;
static int64_t clock_us;
static char *input,token[120],*observed;
#define nvs_open(...) 0
#define nvs_set_blob(h,k,p,l) (memcpy(disk,p,l),missing=0,0)
#define nvs_get_blob(h,k,p,l) (missing?ESP_ERR_NVS_NOT_FOUND:(memcpy(p,disk,48),0))
#define nvs_commit(h) 0
#define nvs_close(h)
#define esp_timer_get_time() clock_us
#define esp_fill_random(p,n) memset(p,12,n)
#define httpd_resp_set_status(q,s) observed=(char*)s
#define httpd_resp_set_type(...)
#define httpd_resp_sendstr(...)
#define httpd_resp_set_hdr(q,k,v) if(!strcmp(k,"Set-Cookie")) strcpy(token,v)
#define httpd_req_get_hdr_value_len(...) 0
#define httpd_req_get_hdr_value_str(q,k,p,n) (strcpy(p,!strcmp(k,"Cookie")?token:"1"),0)
#define httpd_req_recv(q,p,l) (memcpy(p,input,l),(int)(l))
static bool derive(const char *pw,unsigned char *out){memset(out+16,*pw,32);return true;}
''' +code[code.index("static unsigned char verifier"):code.index("static bool derive")]+code[code.index("static bool same"):code.index("static httpd_uri_t routes")]+r'''
static int hit(httpd_req_t*q){observed="ok";return 0;}
static httpd_uri_t route={0,hit};
static int check(char *url,char *pw,char *want){
 httpd_req_t q={url,1,*url=='X'?&route:0,strlen(pw)};
 input=pw;observed="";guarded(&q);extern int printf(const char*,...); if(strcmp(observed,want))printf("%s got %s want %s\n",url,observed,want);return strcmp(observed,want);
}
#define TEST(url,pw,want) if(check(url,pw,want))return __LINE__
int run(void){
 initialized=load_admin();
 if(!initialized||configured||!admin_panel_code()) return __LINE__;
 char pair[80];
 sprintf(pair,"%u\nabcdefghijklmnop",admin_panel_code());
 TEST("/login","a","401 Unauthorized");
 TEST("/pair","wrong\nabcdefghijklmnop","401 Unauthorized");
 clock_us=300000000;
 TEST("/pair",pair,"401 Unauthorized");
 admin_pair_window();
 TEST("/pair",pair,"200 OK");
 if(!configured||admin_panel_code())return __LINE__;
 TEST("X","","ok");
 TEST("/pair",pair,"401 Unauthorized");
 if(!load_admin()||admin_panel_code())return __LINE__;
 TEST("/login","abcdefghijklmnop","200 OK");
 TEST("/logout","","200 OK");
 clock_us=0;
 TEST("X","", "401 Unauthorized");
 for(int i=0;i<5;i++){TEST("/login","b","401 Unauthorized");}
 TEST("/login","a","429 Too Many Requests");
 clock_us+=61000000;TEST("/login","a","200 OK");TEST("X","","ok");
 TEST("/password","a\nbbbbbbbbbbbbbbbb","200 OK");TEST("X","","401 Unauthorized");
 memset(verifier,0,48);if(!load_admin())return -1;
 TEST("/login","a","401 Unauthorized");TEST("/login","bbbbbbbbbbbbbbbb","200 OK");
 clock_us+=901000000;TEST("X","","401 Unauthorized");
 TEST("/login","bbbbbbbbbbbbbbbb","200 OK");TEST("/logout","","200 OK");TEST("X","","401 Unauthorized");
 admin_pair_window();
 sprintf(pair,"%u\ncccccccccccccccc",admin_panel_code());
 TEST("/pair",pair,"200 OK");
 TEST("/login","bbbbbbbbbbbbbbbb","401 Unauthorized");
 TEST("/login","cccccccccccccccc","200 OK");
 return 0;
}
''')
 subprocess.run(["gcc","-std=c11","-ffreestanding","-shared","-nostdlib","-fPIC",str(f),"-o",t+"/check.so"],check=True)
 result=ctypes.CDLL(t+"/check.so").run()
 assert not result,result
 print("PASS admin dispatcher, lockout, change, reload, expiry, logout")
