#pragma once
#include "nvs.h"
#include "esp_timer.h"
#include "mbedtls/pkcs5.h"
#include <string.h>

static unsigned char verifier[48];
static char session[49];
static int64_t expires,blocked;
static unsigned failures;
static bool initialized;
static bool configured;
// Only the HTTP task writes the verifier. The panel and button share
// an eight-digit one-time code with a five-minute deadline.
static unsigned ticket, deadline;
static unsigned seconds_now(void){return (unsigned)(esp_timer_get_time()/1000000);}
void admin_pair_window(void){
    unsigned random;
    esp_fill_random(&random,sizeof random);
    __atomic_store_n(&ticket,0,__ATOMIC_RELEASE);
    __atomic_store_n(&deadline,seconds_now()+300,__ATOMIC_RELAXED);
    __atomic_store_n(&ticket,10000000u+random%90000000u,__ATOMIC_RELEASE);
}
unsigned admin_panel_code(void){
    unsigned value=__atomic_load_n(&ticket,__ATOMIC_ACQUIRE);
    return value && seconds_now()<__atomic_load_n(&deadline,__ATOMIC_RELAXED)?value:0;
}

static bool save_admin(const unsigned char *data) {
    nvs_handle_t h;
    if(nvs_open("web_admin",NVS_READWRITE,&h)!=ESP_OK) return false;
    bool ok=nvs_set_blob(h,"hash",data,48)==ESP_OK && nvs_commit(h)==ESP_OK;
    nvs_close(h);
    if(ok) memcpy(verifier,data,48);
    return ok;
}
static bool load_admin(void) {
    nvs_handle_t h;
    size_t len=48;
    if(nvs_open("web_admin",NVS_READWRITE,&h)!=ESP_OK) return false;
    esp_err_t e=nvs_get_blob(h,"hash",verifier,&len);
    nvs_close(h);
    configured=e==ESP_OK && len==48;
    if(e==ESP_ERR_NVS_NOT_FOUND) admin_pair_window();
    return configured || e==ESP_ERR_NVS_NOT_FOUND;
}
static bool derive(const char *pw,unsigned char *out) {
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    int rc=mbedtls_md_setup(&ctx,mbedtls_md_info_from_type(MBEDTLS_MD_SHA256),1);
    if(!rc) rc=mbedtls_pkcs5_pbkdf2_hmac(&ctx,(const unsigned char*)pw,strlen(pw),out,16,20000,32,out+16);
    mbedtls_md_free(&ctx);
    return !rc;
}
static bool same(const void *a,const void *b,unsigned n) {
    volatile unsigned diff=0;
    for(unsigned i=0;i<n;i++) diff|=((const unsigned char*)a)[i]^((const unsigned char*)b)[i];
    return !diff;
}
static bool valid_cookie(const char *p,int64_t now) {
    if(!session[0] || now>=expires) return false;
    while(p) {
        while(*p==' ') p++;
        if(!strncmp(p,"oled=",5) && strcspn(p+5,";")==48 && same(session,p+5,48)) return true;
        p=strchr(p,';');
        if(p) p++;
    }
    return false;
}
static const char form[]=
"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'><title>AirPlay</title>"
"<style>body{max-width:22em;margin:10vh auto;font:18px system-ui;background:#10202a;color:white}input,button{padding:.7em;margin:.4em;font:inherit}</style>"
"<h2>AirPlay administration</h2><input type=password id=p placeholder='Password or OLED code'><button onclick=\"go('login')\">Sign in</button>"
"<hr><input type=password id=n placeholder='New password (16+ chars)'><button onclick=\"go('pair')\">Set with OLED code</button><button onclick=\"go('password')\">Change password</button>"
"<button onclick=\"go('logout')\">Sign out</button><p id=m></p>"
"<script>async function go(a){let r=await fetch('/'+a,{method:'POST',headers:{'X-OLED':'1'},body:a=='logout'?'':p.value+(a!='login'?'\\n'+n.value:'')});"
"p.value=n.value='';if(r.ok&&(a=='login'||a=='pair'))location.href='/';else m.textContent=await r.text()}</script>";
static const char setup_form[]=
"<!doctype html><meta name=viewport content='width=device-width,initial-scale=1'>"
"<style>body{font:17px system-ui;margin:6vh auto;max-width:22em;padding:1em;background:#10202a;color:white}input,button{display:block;font:inherit;margin:8px 0 16px;padding:8px}</style>"
"<h2>AirPlay setup</h2><form id=f>OLED code<input id=c inputmode=numeric pattern='[0-9]{8}' required>"
"New admin password<input id=p type=password autocomplete=new-password minlength=16 required placeholder='16+ characters'>"
"Home Wi-Fi name<input id=s autocapitalize=none required>Wi-Fi password<input id=w type=password autocomplete=off>"
"<button id=b>Save and connect</button></form><p id=m></p>"
"<script>f.onsubmit=async e=>{e.preventDefault();b.disabled=true;try{"
"let r=await fetch('/pair',{method:'POST',headers:{'X-OLED':'1'},body:c.value+'\\n'+p.value});"
"if(!r.ok)throw Error(await r.text());p.value=c.value='';m.textContent='Password saved. Connecting...';"
"r=await fetch('/connect.json',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid:s.value,pwd:w.value})});"
"w.value='';if(!r.ok)throw Error('Reload to retry Wi-Fi');f.hidden=true;m.textContent='When the LED turns green, rejoin your home Wi-Fi. If red, reload to retry.'"
"}catch(x){m.textContent=x.message;b.disabled=false}}</script>";
static esp_err_t reply(httpd_req_t *q,const char *status,const char *text) {
    httpd_resp_set_status(q,status);
    httpd_resp_set_type(q,(text==form||text==setup_form)?"text/html":"text/plain");
    httpd_resp_sendstr(q,text);
    return q->content_len?ESP_FAIL:ESP_OK;
}
static esp_err_t portal_redirect(httpd_req_t *q) {
    httpd_resp_set_hdr(q,"Location","http://192.168.4.1/");
    return reply(q,"302 Found","Open setup");
}
static esp_err_t guarded(httpd_req_t *q) {
    int64_t now=esp_timer_get_time();
    char cookie[384],origin[160],host[128],flag[4];
    httpd_resp_set_hdr(q,"Cache-Control","no-store");
    httpd_resp_set_hdr(q,"X-Frame-Options","DENY");
    bool valid=httpd_req_get_hdr_value_str(q,"Cookie",cookie,sizeof cookie)==ESP_OK && valid_cookie(cookie,now);
    bool login=!strcmp(q->uri,"/login");
    bool account=!q->user_ctx;
    if(!account && ((httpd_uri_t*)q->user_ctx)->handler==portal_redirect)
        return portal_redirect(q);
    bool pairing=account && !strcmp(q->uri,"/pair");
    if(q->method!=HTTP_GET) {
        if(httpd_req_get_hdr_value_len(q,"Origin") &&
           (httpd_req_get_hdr_value_str(q,"Origin",origin,sizeof origin)!=ESP_OK ||
            httpd_req_get_hdr_value_str(q,"Host",host,sizeof host)!=ESP_OK ||
            strncmp(origin,"http://",7)||strcmp(origin+7,host))) return reply(q,"403 Forbidden","Origin rejected");
        if(account && (httpd_req_get_hdr_value_str(q,"X-OLED",flag,sizeof flag)!=ESP_OK || strcmp(flag,"1")))
            return reply(q,"403 Forbidden","Invalid request");
    }
    if(!configured && !account && q->method==HTTP_GET && !strcmp(q->uri,"/"))
        return reply(q,"200 OK",setup_form);
    if(!valid && !pairing && !(account && login)) return reply(q,"401 Unauthorized",q->method==HTTP_GET?(configured?form:setup_form):"Login required");
    if(valid && strcmp(q->uri,"/status.json") && strcmp(q->uri,"/messages.json")){
        extern void oled_touch(void) __attribute__((weak));
        if(oled_touch) oled_touch();
        expires=now+900000000LL;
    }
    if(!account) {
        httpd_uri_t *route=q->user_ctx;
        q->user_ctx=route->user_ctx;
        return route->handler(q);
    }
    if(q->method==HTTP_GET) return reply(q,"200 OK",form);
    if(!strcmp(q->uri,"/logout")) {
        session[0]=0;
        httpd_resp_set_hdr(q,"Set-Cookie","oled=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
        return reply(q,"200 OK","Signed out");
    }
    if(!initialized || now<blocked) return reply(q,"429 Too Many Requests","Try again in one minute");
    char body[194]={0};
    if(!q->content_len || q->content_len>=sizeof body) return reply(q,"400 Bad Request","Invalid length");
    for(size_t i=0;i<q->content_len;) {
        int n=httpd_req_recv(q,body+i,q->content_len-i);
        if(n<=0) return ESP_FAIL;
        i+=n;
    }
    char *next=strchr(body,'\n');
    if(strlen(body)!=q->content_len || (login && next)) return reply(q,"400 Bad Request","Invalid input");
    if(next) *next++=0;
    unsigned char tmp[48];
    memcpy(tmp,verifier,16);
    unsigned code=admin_panel_code();
    char digits[12];
    snprintf(digits,sizeof digits,"%u",code);
    bool ok=pairing ? code && strlen(body)==8 && same(digits,body,8)
                    : configured && derive(body,tmp)&&same(tmp+16,verifier+16,32);
    memset(body,0,strlen(body));
    if(!ok) {
        if(++failures>=5){ blocked=now+60000000; failures=0; }
        return reply(q,"401 Unauthorized","Invalid password");
    }
    failures=0;
    if(!login) {
        if(!next || strlen(next)<16 || strlen(next)>96 || strpbrk(next,"\r\n"))
            return reply(q,"400 Bad Request","Use 16-96 bytes");
        esp_fill_random(tmp,16);
        if(pairing && code!=admin_panel_code())return reply(q,"401 Unauthorized","Code expired");
        if(!derive(next,tmp))return reply(q,"500 Internal Server Error","Hash failed");
        if(pairing && code!=admin_panel_code())return reply(q,"401 Unauthorized","Code expired");
        if(!save_admin(tmp)) return reply(q,"500 Internal Server Error","Save failed");
        configured=true;
        __atomic_store_n(&ticket,0,__ATOMIC_RELEASE);
        session[0]=0;
        if(!pairing) return reply(q,"200 OK","Password changed. Sign in again.");
    }
    unsigned char rnd[24];
    esp_fill_random(rnd,sizeof rnd);
    for(int i=0;i<24;i++) sprintf(session+2*i,"%02x",rnd[i]);
    expires=now+900000000LL;
    snprintf(cookie,sizeof cookie,"oled=%s; Path=/; HttpOnly; SameSite=Strict",session);
    httpd_resp_set_hdr(q,"Set-Cookie",cookie);
    return reply(q,"200 OK","Signed in");
}
static httpd_uri_t routes[32];
static unsigned used;
static void protect(httpd_handle_t server,httpd_uri_t *route) {
    if(used>=32) return;
    routes[used]=*route;
    route->user_ctx=&routes[used++];
    route->handler=guarded;
    httpd_register_uri_handler(server,route);
}
static void admin_start(httpd_handle_t server) {
    used=0;
    session[0]=0;
    initialized=load_admin();
    const char *names[]={"/account","/login","/password","/logout","/pair"};
    for(int i=0;i<5;i++){
        httpd_uri_t u={.uri=names[i],.method=i?HTTP_POST:HTTP_GET,.handler=guarded};
        httpd_register_uri_handler(server,&u);
    }
}
