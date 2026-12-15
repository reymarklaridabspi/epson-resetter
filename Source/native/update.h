#ifndef ERP_UPDATE_H
#define ERP_UPDATE_H
extern const unsigned char APP_UPDATE_PS[];
extern const unsigned APP_UPDATE_PS_LEN;
static volatile int g_app_update_busy;

static int app_update_supported(void) {
#ifdef APP_WINDOWS
    return 1;
#else
    return 0;
#endif
}
static void api_app_update_status(sock_t s) {
    char path[1300];size_t n=0;Json status={0};Buf b={0};
    join(path,sizeof path,g_data,"app-autocheck.txt");char *pref=plat_read_tail(path,8,&n);int auto_check=!pref||pref[0]!='0';free(pref);
    join(path,sizeof path,g_data,"app-update-status.json");char *text=plat_read_tail(path,131072,&n);
    if(text)jparse(&status,text,n);
    free(text);b_str(&b,"{\"ok\":true,\"currentVersion\":\"" VERSION "\",\"supported\":");b_str(&b,app_update_supported()?"true":"false");
    b_str(&b,",\"autoCheck\":");b_str(&b,auto_check?"true":"false");b_str(&b,",\"tokenStored\":");b_str(&b,plat_github_token_present()?"true":"false");
    plat_lock(0);int busy=g_app_update_busy;plat_unlock(0);b_str(&b,",\"busy\":");b_str(&b,busy?"true":"false");b_str(&b,",\"update\":");
    if(status.text&&status.t[0].type=='{')jraw(&b,&status,0);else b_str(&b,"null");b_str(&b,"}");
    respond(s,200,"application/json",b.p,b.n,0);free(b.p);jfree(&status);
}
static int app_update_paths(char *ps,size_t pcap,char *script,size_t scap) {
    char root[1100];if(!plat_getenv("SystemRoot",root,sizeof root))return 0;
    if(!join(ps,pcap,root,"System32\\WindowsPowerShell\\v1.0\\powershell.exe")||!plat_exists(ps))return 0;
    if(!join(script,scap,g_data,"app-updater-" VERSION ".ps1"))return 0;
    return plat_write(script,APP_UPDATE_PS,APP_UPDATE_PS_LEN);
}
static void api_app_update(sock_t s,Req *r,const char *action) {
    if(!app_update_supported()){json_err(s,"App updates are available in the Windows executable.");return;}
    if(!strcmp(action,"token")) {
        if(r->blen>1024||(r->blen&&r->blen<20)){json_err(s,"Enter a valid GitHub access token, or leave it blank to remove the saved token.");return;}
        for(size_t i=0;i<r->blen;i++){char c=r->body[i];if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-')){json_err(s,"The access token contains invalid characters.");return;}}
        int ok=plat_github_token_save(r->body);memset(r->body,0,r->blen);
        if(!ok)json_err(s,"Windows could not save the token in Credential Manager.");else respond(s,200,"application/json","{\"ok\":true}",11,0);
        return;
    }
    if(!strcmp(action,"preferences")) {
        if(r->blen!=1||(r->body[0]!='0'&&r->body[0]!='1')){json_err(s,"Invalid update preference.");return;}
        char path[1300];join(path,sizeof path,g_data,"app-autocheck.txt");
        if(!plat_write(path,r->body,1))json_err(s,"Could not save the update preference.");else respond(s,200,"application/json","{\"ok\":true}",11,0);
        return;
    }
    if(r->blen){json_err(s,"Update actions do not accept paths, URLs or commands.");return;}
    plat_lock(0);if(g_app_update_busy||g_shutdown){plat_unlock(0);json_err(s,"Another app update action is running.");return;}g_app_update_busy=1;plat_unlock(0);
    char ps[1300],script[1300],pid[24],port[16];char *out=NULL;size_t len=0;int code=-1,ran=0,install=!strcmp(action,"install");Json result={0};
    const char *error=NULL;int printer_lock=0;
    if(!app_update_paths(ps,sizeof ps,script,sizeof script)){error="The update helper could not be prepared. Check folder access and Windows PowerShell.";goto done;}
    if(install){plat_lock(1);printer_lock=1;}
    const char *a[]={"-NoProfile","-NonInteractive","-ExecutionPolicy","Bypass","-File",script,"-Action",install?"Validate":!strcmp(action,"stage")?"Stage":"Check","-AppPath",plat_exe_path(),"-DataPath",g_data,"-CurrentVersion",VERSION};
    ran=plat_run(ps,a,14,g_dir,&out,&len,&code,!strcmp(action,"stage")?180000:60000);
    if(!ran||!out||!jparse(&result,out,len)||result.t[0].type!='{'){error="The update helper did not return a result. The installed app is unchanged; check again before retrying.";goto done;}
    if(install&&code==0&&jtrue(&result,jget(&result,0,"ok"))){
        fmt(pid,sizeof pid,"%u",plat_pid());fmt(port,sizeof port,"%d",g_port);
        const char *launch[]={"-NoProfile","-NonInteractive","-ExecutionPolicy","Bypass","-File",script,"-Action","Install","-AppPath",plat_exe_path(),"-DataPath",g_data,"-CurrentVersion",VERSION,"-ParentProcessId",pid,"-RestartPort",port};
        if(!plat_launch_background(ps,launch,18,g_dir)){error="Windows could not start the installer. The current app is still running.";goto done;}
        g_shutdown=1;logf_("UPDATE","verified app update queued; restarting");
        respond(s,200,"application/json","{\"ok\":true,\"restarting\":true}",29,0);goto cleanup;
    }
    logf_("UPDATE","app %s: %s",action,code==0?"completed":"failed");respond(s,200,"application/json",out,len,0);goto cleanup;
done: json_err(s,error?error:"The app update could not be completed.");
cleanup:
    if(printer_lock)plat_unlock(1);
    free(out);jfree(&result);plat_lock(0);g_app_update_busy=0;plat_unlock(0);g_last=plat_ms();
}
#endif
