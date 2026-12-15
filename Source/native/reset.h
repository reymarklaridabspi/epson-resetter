#ifndef ERP_RESET_H
#define ERP_RESET_H
/* Included by the host after its HTTP and engine helpers. Lock 1 spans the
 * complete check/write/verify operation; lock 0 protects durable records. */
#include "json.h"
static char g_attemptdir[1200];

static int engine_result(const char *verb,const char *model,const char *ip,const char *iface,Json *result,char *err,size_t cap) {
    const char *a[10]={verb,"--json","--no-update"};int n=3;
    if(model&&*model){a[n++]="--model";a[n++]=model;}
    if(ip&&*ip){a[n++]="--ip";a[n++]=ip;}else if(iface&&*iface){a[n++]="--interface";a[n++]=iface;}
    char cmd[400]="";for(int k=0;k<n;k++){size_t z=strlen(cmd);fmt(cmd+z,sizeof cmd-z,"%s%s",z?" ":"",a[k]);}
    logf_("RUN","%s%s",!strcmp(verb,"--yes")||!strcmp(verb,"--force-yes")?"[WRITE] ":"",cmd);
    char *out=NULL;size_t len=0;int code=-1;
    int ran=plat_run(g_eng,a,n,g_engdir,&out,&len,&code,g_runto);
    if(!ran){free(out);cpy(err,cap,"Windows could not start the EWR engine.");return 0;}
    Buf log={0};char head[48];fmt(head,sizeof head,"exit=%d\r\n",code);b_str(&log,head);if(out)b_add(&log,out,len>20000?20000:len);utf8_clean(log.p,log.n);log_raw("OUT",log.p,log.n);free(log.p);
    for(size_t pos=0;out&&pos<len;){size_t end=pos;while(end<len&&out[end]!='\n')end++;Json line={0};
        if(jparse(&line,out+pos,end-pos)&&jeq(&line,jget(&line,0,"type"),"result")){jfree(result);*result=line;}else jfree(&line);pos=end+1;
    }free(out);
    if(!result->text){cpy(err,cap,"EWR stopped without a complete result. The write outcome may be unknown; read the printer before another attempt.");return 0;}
    if(code || !jtrue(result,jget(result,0,"ok"))){if(!jstr(result,jget(result,0,"error"),err,cap))cpy(err,cap,"EWR did not confirm the operation.");return 0;}
    int d=jget(result,0,"data");if(d<0||result->t[d].type!='{'){cpy(err,cap,"EWR returned no usable printer data.");return 0;}return 1;
}

/* UI reads append one record; no client may replace or fabricate reset records. */
static int reading_valid(const Json *j) {
    char value[200];
    if(j->t[0].type!='{'||!jeq(j,jget(j,0,"type"),"read")||!jstr(j,jget(j,0,"model"),value,sizeof value)||!*value)return 0;
    for(int i=1;i<j->t[0].next;i=j->t[i+1].next){
        if(jeq(j,i,"type")||jeq(j,i,"model")||jeq(j,i,"ts"))continue;
        if(jeq(j,i,"serial")||jeq(j,i,"via")){if(!jstr(j,i+1,value,sizeof value))return 0;continue;}
        if(!jeq(j,i,"pads")||j->t[i+1].type!='[')return 0;
        for(int p=i+2;p<j->t[i+1].next;p=j->t[p].next){
            if(j->t[p].type!='['||j->t[p].count!=3||!jstr(j,p+1,value,sizeof value))return 0;
            for(int v=p+2;v<j->t[p].next;v=j->t[v].next)if(j->t[v].type!='0'&&j->t[v].type!='n')return 0;
        }
    }return 1;
}
static void history_append(sock_t s,Req *r) {
    Json rec={0},old={0};char ts[24];Buf b={0};int ok=0;
    if(r->blen>16384||!jparse(&rec,r->body,r->blen)||!reading_valid(&rec)){jfree(&rec);json_err(s,"History accepts one valid reading at a time.");return;}
    if(r->blen>16384){jfree(&rec);json_err(s,"Reading record is too large.");return;}
    plat_lock(0);size_t size=0;char *text=plat_read_tail(g_histfile,1200000,&size);
    int valid=!plat_exists(g_histfile)||(text&&plat_size(g_histfile)==(long long)size&&jparse(&old,text,size)&&old.t[0].type=='[');
    if(valid){b_str(&b,"[");int count=0,skip=old.text&&old.t[0].count>=999?old.t[0].count-999:0;
        for(int i=old.text?1:0;old.text&&i<old.t[0].next;i=old.t[i].next){if(skip){skip--;continue;}if(count++)b_str(&b,",");jraw(&b,&old,i);}
        if(count)b_str(&b,","); /* Server timestamp wins over a browser clock. */
        plat_now(ts,sizeof ts);b_str(&b,"{\"ts\":");jq(&b,ts);
        for(int i=1;i<rec.t[0].next;i=rec.t[i+1].next){if(jeq(&rec,i,"ts"))continue;b_str(&b,",");jraw(&b,&rec,i);b_str(&b,":");jraw(&b,&rec,i+1);}b_str(&b,"}]");
        ok=b.n<=1048576&&plat_write(g_histfile,b.p,b.n);
    }free(text);jfree(&old);plat_unlock(0);jfree(&rec);free(b.p);
    if(!ok){logf_("ERR","could not append service reading; existing history preserved");json_err(s,"Could not save the service reading. Existing history was preserved.");}
    else respond(s,200,"application/json","{\"ok\":true}",11,0);
}

typedef struct { char names[1000][64];int n; } AttemptNames;
static void attempt_name(const char *name,long long size,long long mtime,void *ctx) {
    (void)size;(void)mtime;AttemptNames *a=ctx;size_t n=strlen(name);if(n!=48||strcmp(name+43,".json"))return;
    for(size_t k=0;k<43;k++)if(k==10?name[k]!='-':jhex(name[k])<0)return;
    int p=0;while(p<a->n&&strcmp(a->names[p],name)<0)p++;
    if(a->n==1000){if(!p)return;memmove(a->names,a->names+1,999*sizeof a->names[0]);a->n--;p--;}
    memmove(a->names+p+1,a->names+p,(size_t)(a->n-p)*sizeof a->names[0]);cpy(a->names[p],sizeof a->names[p],name);a->n++;
}
static void history_get(sock_t s) {
    Buf b={0};Json old={0};size_t len=0;int count=0;AttemptNames *names=calloc(1,sizeof *names);
    if(!names){json_err(s,"Not enough memory to read service history.");return;}
    plat_lock(0);char *text=plat_read_tail(g_histfile,1200000,&len);
    if(plat_exists(g_histfile)&&(!text||plat_size(g_histfile)!=(long long)len||!jparse(&old,text,len)||old.t[0].type!='[')){
        free(text);jfree(&old);free(names);plat_unlock(0);json_err(s,"Service history is damaged. Existing files were preserved.");return;
    }
    b_str(&b,"[");for(int i=old.text?1:0;old.text&&i<old.t[0].next;i=old.t[i].next){if(count++)b_str(&b,",");jraw(&b,&old,i);}free(text);jfree(&old);
    plat_list_dir(g_attemptdir,attempt_name,names);int damaged=0;
    for(int k=0;k<names->n;k++){char path[1300];join(path,sizeof path,g_attemptdir,names->names[k]);text=plat_read_tail(path,2u*1024u*1024u,&len);Json rec={0};
        if(text&&plat_size(path)==(long long)len&&jparse(&rec,text,len)&&rec.t[0].type=='{'){if(count++)b_str(&b,",");jraw(&b,&rec,0);}else damaged=1;free(text);jfree(&rec);
    }plat_unlock(0);free(names);b_str(&b,"]");
    if(damaged)json_err(s,"A reset service record is damaged or unreadable. Existing files were preserved.");else respond(s,200,"application/json",b.p,b.n,0);free(b.p);
}

static int request_id(const char *s){if(strlen(s)!=32)return 0;for(int k=0;k<32;k++)if(jhex(s[k])<0)return 0;return 1;}
typedef struct { const char *id;char *path;size_t cap;int found; } AttemptFind;
static void attempt_match(const char *name,long long size,long long time,void *ctx){
    (void)size;(void)time;AttemptFind *f=ctx;
    if(strlen(name)==48&&!strcmp(name+43,".json")&&!strncmp(name+11,f->id,32)){join(f->path,f->cap,g_attemptdir,name);f->found=1;}
}
static int attempt_find(const char *id,char *path,size_t cap) {AttemptFind f={id,path,cap,0};plat_list_dir(g_attemptdir,attempt_match,&f);return f.found;}
static long long attempt_age(const char *path){const char *p=path+strlen(g_attemptdir)+1;long long epoch=0;for(int i=0;i<10;i++){if(p[i]<'0'||p[i]>'9')return -1;epoch=epoch*10+p[i]-'0';}return plat_epoch()-epoch;}
typedef struct { char id[40],ts[24],model[64],serial[160],via[100],ip[32],iface[8],transport[8],path[1300],status[32],error[700];int force,force_yes;Json pre,result;Buf changes; } Reset;
static int attempt_save(Reset *x) {
    Buf b={0};char backupdir[1200];join(backupdir,sizeof backupdir,g_engdir,"backups");
    b_str(&b,"{\"type\":\"reset\",\"id\":");jq(&b,x->id);b_str(&b,",\"ts\":");jq(&b,x->ts);b_str(&b,",\"model\":");jq(&b,x->model);b_str(&b,",\"serial\":");jq(&b,x->serial);
    b_str(&b,",\"via\":");jq(&b,x->via);b_str(&b,",\"status\":");jq(&b,x->status);b_str(&b,",\"ok\":");b_str(&b,!strcmp(x->status,"verified")?"true":"false");
    b_str(&b,",\"force\":");b_str(&b,x->force?"true":"false");b_str(&b,",\"forceYes\":");b_str(&b,x->force_yes?"true":"false");b_str(&b,",\"error\":");jq(&b,x->error);
    b_str(&b,",\"backupDirectory\":");jq(&b,backupdir);b_str(&b,",\"changes\":");b_str(&b,x->changes.p?x->changes.p:"[]");
    if(x->pre.text){b_str(&b,",\"preflight\":");jraw(&b,&x->pre,jget(&x->pre,0,"data"));}
    if(x->result.text){b_str(&b,",\"engineResult\":");jraw(&b,&x->result,0);}
    b_str(&b,"}");plat_lock(0);int ok=b.n<=2u*1024u*1024u&&plat_write(x->path,b.p,b.n);plat_unlock(0);free(b.p);return ok;
}
static int array_bytes(const Json *j,int array,int *values,int require_nonempty) {
    if(array<0||j->t[array].type!='['||(require_nonempty&&!j->t[array].count)||j->t[array].count>65536)return 0;
    for(int i=array+1;i<j->t[array].next;i=j->t[i].next){int address,value;
        if(!jint(j,jget(j,i,"address"),&address)||!jint(j,jget(j,i,"value"),&value)||address<0||address>65535||value<0||value>255||values[address]>=0)return 0;
        values[address]=value;
    }return 1;
}
static int percent_full(const Json *j,int i) {
    if(i<0||j->t[i].type!='0'||j->text[j->t[i].start]=='-')return 0;
    double value=0,scale=1;int fraction=0;size_t p=j->t[i].start;
    for(;p<j->t[i].end&&j->text[p]!='e'&&j->text[p]!='E';p++){
        if(j->text[p]=='.'){fraction=1;continue;}
        if(fraction){scale*=.1;value+=(j->text[p]-'0')*scale;}else value=value*10+j->text[p]-'0';
    }
    if(p<j->t[i].end){p++;int negative=0,exponent=0;if(j->text[p]=='+'||j->text[p]=='-')negative=j->text[p++]=='-';
        for(;p<j->t[i].end;p++){if(exponent<400)exponent=exponent*10+j->text[p]-'0';}
        if(exponent>400)exponent=400;
        while(exponent--)value*=negative?.1:10;
    }return value>=100;
}
static void api_reset(sock_t s,Req *r) {
    if(g_shutdown){json_err(s,"The app is restarting to finish an update.");return;}
    Json req={0};Reset *x=calloc(1,sizeof *x);int *plan=NULL,*after=NULL,*before=NULL;int held=0,started=0,verified=0,needs_force=0;char prior[40]="",iface[8]="",transport[8]="";char save_warning[180]="";
    if(!x){json_err(s,"Not enough memory for a reset.");return;}
    if(r->blen>4096||!jparse(&req,r->body,r->blen)||req.t[0].type!='{'||!jstr(&req,jget(&req,0,"requestId"),x->id,sizeof x->id)||!request_id(x->id)||
       !jstr(&req,jget(&req,0,"model"),x->model,sizeof x->model)||!model_ok(x->model)||!jstr(&req,jget(&req,0,"serial"),x->serial,sizeof x->serial)||!*x->serial||
       !jstr(&req,jget(&req,0,"transport"),transport,sizeof transport)||
       (!strcmp(transport,"net")?(!jstr(&req,jget(&req,0,"address"),x->ip,sizeof x->ip)||!ip_ok(x->ip)):strcmp(transport,"usb"))){cpy(x->error,sizeof x->error,"A reset requires a valid target, serial number and unique request ID.");goto finish;}
    for(int i=1;i<req.t[0].next;i=req.t[i+1].next)if(!jeq(&req,i,"requestId")&&!jeq(&req,i,"model")&&!jeq(&req,i,"serial")&&!jeq(&req,i,"transport")&&!jeq(&req,i,"address")&&!jeq(&req,i,"interface")&&!jeq(&req,i,"force")&&!jeq(&req,i,"forceYes")&&!jeq(&req,i,"escalationOf")){cpy(x->error,sizeof x->error,"Unknown reset option.");goto finish;}
    if(jget(&req,0,"interface")>=0&&(!jstr(&req,jget(&req,0,"interface"),iface,sizeof iface)||(*iface&&(!iface_ok(iface)||atoi(iface)<1))||*x->ip)){cpy(x->error,sizeof x->error,"Invalid USB interface.");goto finish;}
    for(int k=0;k<2;k++){int t=jget(&req,0,k?"forceYes":"force");if(t>=0&&req.t[t].type!='t'&&req.t[t].type!='f'){cpy(x->error,sizeof x->error,"Reset confirmations must be boolean values.");goto finish;}}
    x->force=jtrue(&req,jget(&req,0,"force"));x->force_yes=jtrue(&req,jget(&req,0,"forceYes"));cpy(x->iface,sizeof x->iface,iface);cpy(x->transport,sizeof x->transport,transport);
    if(*x->ip)fmt(x->via,sizeof x->via,"network %s",x->ip);else fmt(x->via,sizeof x->via,"USB%s%s",*iface?" interface ":" automatic",iface);
    plat_lock(1);held=1;g_busy++;char duplicate[1300];
    if(g_shutdown){cpy(x->error,sizeof x->error,"The app is restarting to finish an update.");goto finish;}
    if(attempt_find(x->id,duplicate,sizeof duplicate)){cpy(x->error,sizeof x->error,"This reset request was already handled. Read the printer again before creating another attempt.");goto finish;}
    char filename[64];fmt(filename,sizeof filename,"%010lld-%s.json",plat_epoch(),x->id);join(x->path,sizeof x->path,g_attemptdir,filename);plat_now(x->ts,sizeof x->ts);cpy(x->status,sizeof x->status,"checking");
    if(!attempt_save(x)){cpy(x->error,sizeof x->error,"Could not save the reset attempt. Nothing was written to the printer.");goto finish;}started=1;
    logf_("RESET","%s %s via %s force=%d%s",x->model,x->serial,x->via,x->force,x->force_yes?" FORCE-YES (last resort)":"");
    if(x->force_yes){char path[1300];Json previous={0};size_t len=0;char *text=NULL;char m[64],sn[160],via_[100];
        int allowed=jstr(&req,jget(&req,0,"escalationOf"),prior,sizeof prior)&&request_id(prior)&&attempt_find(prior,path,sizeof path);
        if(allowed){text=plat_read_tail(path,2u*1024u*1024u,&len);allowed=text&&jparse(&previous,text,len)&&jeq(&previous,jget(&previous,0,"status"),"awaiting-force")&&
            jstr(&previous,jget(&previous,0,"model"),m,sizeof m)&&!strcmp(m,x->model)&&jstr(&previous,jget(&previous,0,"serial"),sn,sizeof sn)&&!strcmp(sn,x->serial)&&
            jstr(&previous,jget(&previous,0,"via"),via_,sizeof via_)&&!strcmp(via_,x->via)&&attempt_age(path)>=0&&attempt_age(path)<=600;
            /* Consume the escalation durably before a write; it cannot be replayed. */
            if(allowed){char *status=(char *)find(text,len,"\"awaiting-force\"");if(status){memcpy(status+1,"force-consumed",14);allowed=plat_write(path,text,len);}else allowed=0;}
        }free(text);jfree(&previous);if(!allowed){cpy(x->error,sizeof x->error,"Force write requires a recent refusal for this exact printer and connection. Read it again and try a normal reset first.");goto finish;}
    }
    if(!*x->ip&&!*iface){Json list={0};if(!engine_result("--list",NULL,NULL,NULL,&list,x->error,sizeof x->error)){jfree(&list);goto finish;}
        int arr=jget(&list,jget(&list,0,"data"),"interfaces"),matches=0;
        if(arr>=0&&list.t[arr].type=='[')for(int i=arr+1;i<list.t[arr].next;i=list.t[i].next){char model[64];if(jstr(&list,jget(&list,i,"model_match"),model,sizeof model)&&!strcmp(model,x->model))matches++;}
        jfree(&list);if(matches!=1){cpy(x->error,sizeof x->error,"USB selection is ambiguous. Scan again and choose an identified USB interface.");goto finish;}
    }
    if(!engine_result("--dry-run",x->model,x->ip,iface,&x->pre,x->error,sizeof x->error))goto finish;
    int d=jget(&x->pre,0,"data"),printer=jget(&x->pre,d,"printer");char serial[160];
    if(!jstr(&x->pre,jget(&x->pre,printer,"serial"),serial,sizeof serial)||strcmp(serial,x->serial)){cpy(x->error,sizeof x->error,"The connected printer is not the one you read. Read it again.");goto finish;}
    if(!jeq(&x->pre,jget(&x->pre,d,"model"),x->model)||!jeq(&x->pre,jget(&x->pre,d,"target"),"waste")){cpy(x->error,sizeof x->error,"The printer model or reset target does not match the selected printer.");goto finish;}
    plan=malloc(65536*sizeof *plan);after=malloc(65536*sizeof *after);before=malloc(65536*sizeof *before);
    if(!plan||!after||!before){cpy(x->error,sizeof x->error,"Not enough memory to verify counter bytes.");goto finish;}
    for(int k=0;k<65536;k++)plan[k]=after[k]=before[k]=-1;
    int planned=jget(&x->pre,d,"planned_writes"),pads=jget(&x->pre,d,"pads"),covers=jget(&x->pre,d,"reset_covers");
    if(!array_bytes(&x->pre,planned,plan,1)||((pads<0||x->pre.t[pads].type!='['||!x->pre.t[pads].count)&&(covers<0||x->pre.t[covers].type!='['||!x->pre.t[covers].count))){cpy(x->error,sizeof x->error,"The waste counters could not be read or there is no usable waste-pad reset plan. Nothing was written.");goto finish;}
    int full=jnum(&x->pre,printer,"error_code",16)||jnum(&x->pre,printer,"error_code",44);
    if(pads>=0&&x->pre.t[pads].type=='[')for(int i=pads+1;i<x->pre.t[pads].next;i=x->pre.t[i].next){int used,max;if(jint(&x->pre,jget(&x->pre,i,"used"),&used)&&jint(&x->pre,jget(&x->pre,i,"max"),&max)&&max>0&&used>=max)full=1;if(percent_full(&x->pre,jget(&x->pre,i,"percent")))full=1;}
    if(!full&&!x->force&&!x->force_yes){cpy(x->error,sizeof x->error,"The waste-pad service limit is not reached. Nothing was written.");goto finish;}
    cpy(x->status,sizeof x->status,"writing");if(!attempt_save(x)){cpy(x->error,sizeof x->error,"Could not save preflight checks. Nothing was written to the printer.");goto finish;}
    if(!engine_result(x->force_yes?"--force-yes":"--yes",x->model,x->ip,iface,&x->result,x->error,sizeof x->error)){
        needs_force=!x->force_yes&&find(x->error,strlen(x->error),"force-yes")!=NULL;goto finish;
    }
    d=jget(&x->result,0,"data");int chk=jget(&x->result,d,"verification"),writes=jget(&x->result,d,"writes"),total=0,ov=jget(&x->result,d,"overrides");
    verified=jeq(&x->result,jget(&x->result,d,"target"),"waste")&&jeq(&x->result,jget(&x->result,d,"model"),x->model)&&jeq(&x->result,jget(&x->result,d,"phase"),"done")&&
        jtrue(&x->result,jget(&x->result,chk,"ran"))&&jnum(&x->result,chk,"mismatches",0)&&jnum(&x->result,chk,"unread",0)&&jint(&x->result,jget(&x->result,writes,"total"),&total)&&total>0&&jnum(&x->result,writes,"verified",total)&&
        (ov<0||(x->result.t[ov].type=='['&&!x->result.t[ov].count))&&array_bytes(&x->result,jget(&x->result,d,"after"),after,1)&&array_bytes(&x->result,jget(&x->result,d,"before"),before,1);
    int count=0;b_str(&x->changes,"[");for(int k=0;k<65536;k++)if(plan[k]>=0){if(after[k]!=plan[k]||before[k]<0)verified=0;char row[80];fmt(row,sizeof row,"%s[%d,%d,%d]",count++?",":"",k,before[k],plan[k]);b_str(&x->changes,row);}b_str(&x->changes,"]");if(count!=total)verified=0;
    if(!verified)cpy(x->error,sizeof x->error,"The read-back did not confirm every counter byte. Read the printer again. No retry was made.");
finish:
    if(started){cpy(x->status,sizeof x->status,verified?"verified":needs_force?"awaiting-force":!strcmp(x->status,"writing")?"unverified":"failed");
        if(!attempt_save(x))cpy(save_warning,sizeof save_warning,"The final service record could not be saved. The earlier attempt remains on disk; read the printer before another reset.");
        logf_(verified?"RESET":"ERR","%s: %s%s",x->id,verified?"verified":x->error,*save_warning?" (final history save failed)":"");
    }
    if(held){g_busy--;g_last=plat_ms();plat_unlock(1);}
    Buf response={0};b_str(&response,verified?"{\"ok\":true":"{\"ok\":false");b_str(&response,",\"attemptId\":");jq(&response,x->id);b_str(&response,",\"error\":");jq(&response,x->error);
    b_str(&response,",\"needsForceYes\":");b_str(&response,needs_force?"true":"false");b_str(&response,",\"historyWarning\":");jq(&response,save_warning);b_str(&response,",\"changes\":");b_str(&response,x->changes.p?x->changes.p:"[]");b_str(&response,"}");respond(s,200,"application/json",response.p,response.n,0);
    free(response.p);free(plan);free(after);free(before);free(x->changes.p);jfree(&x->pre);jfree(&x->result);free(x);jfree(&req);
}
#endif
