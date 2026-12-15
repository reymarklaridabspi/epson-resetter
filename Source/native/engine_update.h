#ifndef ERP_ENGINE_UPDATE_H
#define ERP_ENGINE_UPDATE_H
extern const unsigned char ENGINE_UPDATE_PS[];
extern const unsigned ENGINE_UPDATE_PS_LEN;

static void api_engine_update_status(sock_t s) {
    char path[1300];size_t n=0;Json status={0};Buf b={0};
    join(path,sizeof path,g_data,"engine-update-status.json");char *text=plat_read_tail(path,131072,&n);
    if(text)jparse(&status,text,n);
    b_str(&b,"{\"ok\":true,\"supported\":");b_str(&b,app_update_supported()?"true":"false");
    plat_lock(0);int busy=g_app_update_busy;plat_unlock(0);b_str(&b,",\"busy\":");b_str(&b,busy?"true":"false");b_str(&b,",\"update\":");
    if(status.text&&status.t[0].type=='{')jraw(&b,&status,0);else b_str(&b,"null");b_str(&b,"}");
    respond(s,200,"application/json",b.p,b.n,0);free(b.p);jfree(&status);
}
static void api_engine_update(sock_t s,Req *r,const char *action) {
    if(!app_update_supported()){json_err(s,"Engine installation is available in the Windows executable.");return;}
    if(r->blen){json_err(s,"Engine update actions do not accept paths, URLs or commands.");return;}
    plat_lock(0);if(g_app_update_busy||g_shutdown){plat_unlock(0);json_err(s,"Another update action is running.");return;}g_app_update_busy=1;plat_unlock(0);
    char ps[1300],shared[1300],script[1300];char *out=NULL;size_t len=0;int code=-1,printer_lock=0;Json result={0};
    const char *error=NULL;
    if(!app_update_paths(ps,sizeof ps,shared,sizeof shared)||!join(script,sizeof script,g_data,"engine-updater-" VERSION ".ps1")||!plat_write(script,ENGINE_UPDATE_PS,ENGINE_UPDATE_PS_LEN)){error="The engine update helper could not be prepared.";goto done;}
    /* All engine invocations use this lock. No binary replacement during a read or reset. */
    if(!strcmp(action,"Install")){plat_lock(1);printer_lock=1;}
    const char *a[]={"-NoProfile","-NonInteractive","-ExecutionPolicy","Bypass","-File",script,"-EngineAction",action,"-SharedHelper",shared,"-EnginePath",g_eng,"-DataPath",g_data};
    int ran=plat_run(ps,a,14,g_dir,&out,&len,&code,!strcmp(action,"Stage")?180000:60000);
    if(!ran||!out||!jparse(&result,out,len)||result.t[0].type!='{'){error="The engine updater did not return a result. Check its status before retrying.";goto done;}
    logf_("UPDATE","engine %s: %s",action,code==0&&jtrue(&result,jget(&result,0,"ok"))?"completed":"failed");
    respond(s,200,"application/json",out,len,0);goto cleanup;
done:json_err(s,error?error:"The engine update could not be completed.");
cleanup:
    if(printer_lock)plat_unlock(1);
    free(out);jfree(&result);plat_lock(0);g_app_update_busy=0;plat_unlock(0);g_last=plat_ms();
}
#endif
