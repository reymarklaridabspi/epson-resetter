#ifndef ERP_JSON_H
#define ERP_JSON_H
/* Strict, bounded JSON reader. Tokens retain source spans for lossless journals. */
#include "util.h"
typedef struct { size_t start, end; int next, count; char type; } Jtok;
typedef struct { char *text; Jtok *t; int n, cap; size_t pos, len; } Json;
static inline void jfree(Json *j) { free(j->text); free(j->t); memset(j, 0, sizeof *j); }
static inline void jspace(Json *j) { while (j->pos < j->len && strchr(" \r\n\t", j->text[j->pos])) j->pos++; }
static inline int jhex(char c) { return c >= '0' && c <= '9' ? c-'0' : c >= 'a' && c <= 'f' ? c-'a'+10 : c >= 'A' && c <= 'F' ? c-'A'+10 : -1; }
static inline int jvalue(Json *j, int depth) {
    jspace(j); if (depth > 48 || j->pos >= j->len || j->n >= j->cap) return -1;
    int id = j->n++; Jtok *t = &j->t[id]; t->start = j->pos; t->type = j->text[j->pos++];
    if (t->type == '{' || t->type == '[') {
        char close = t->type == '{' ? '}' : ']'; jspace(j);
        if (j->pos < j->len && j->text[j->pos] == close) j->pos++;
        else for (;;) {
            if (t->type == '{') {
                int k = j->n; if (j->pos >= j->len || j->text[j->pos] != '"' || jvalue(j, depth+1) < 0) return -1;
                /* Reject escaped object keys and duplicates: API keys are ASCII literals. */
                for (size_t x=j->t[k].start+1; x+1<j->t[k].end; x++) if (j->text[x]=='\\') return -1;
                for (int x=id+1; x<k; x=j->t[x+1].next) if (j->t[x].end-j->t[x].start == j->t[k].end-j->t[k].start && !memcmp(j->text+j->t[x].start,j->text+j->t[k].start,j->t[k].end-j->t[k].start)) return -1;
                jspace(j); if (j->pos >= j->len || j->text[j->pos++] != ':') return -1;
            }
            if (jvalue(j, depth+1) < 0) return -1;
            t->count++; jspace(j); if (j->pos >= j->len) return -1;
            char c=j->text[j->pos++]; if(c==close) break; if(c!=',') return -1; jspace(j);
        }
    } else if (t->type == '"') {
        int closed=0;
        while (j->pos < j->len) {
            unsigned char c=(unsigned char)j->text[j->pos++]; if(c=='"'){closed=1;break;} if(c<32) return -1;
            if(c=='\\') { if(j->pos>=j->len) return -1; char e=j->text[j->pos++];
                if(e=='u'){for(int k=0;k<4;k++) if(j->pos>=j->len || jhex(j->text[j->pos++])<0) return -1;}
                else if(!strchr("\"\\/bfnrt",e)) return -1;
            } else if(c>=128) { size_t n=utf8_seq((const unsigned char *)j->text,j->pos-1,j->len); if(!n)return -1; j->pos+=n-1; }
        }
        if(!closed)return -1;
    } else {
        j->pos=t->start; const char *lit=NULL;
        if(t->type=='t')lit="true"; else if(t->type=='f')lit="false"; else if(t->type=='n')lit="null";
        if(lit){size_t n=strlen(lit);if(j->len-j->pos<n || memcmp(j->text+j->pos,lit,n))return -1;j->pos+=n;}
        else { t->type='0'; if(j->text[j->pos]=='-')j->pos++;
            if(j->pos>=j->len)return -1;
            if(j->text[j->pos]=='0')j->pos++;
            else {if(j->text[j->pos]<'1'||j->text[j->pos]>'9')return -1;while(j->pos<j->len&&j->text[j->pos]>='0'&&j->text[j->pos]<='9')j->pos++;}
            if(j->pos<j->len&&j->text[j->pos]=='.'){size_t p=++j->pos;while(j->pos<j->len&&j->text[j->pos]>='0'&&j->text[j->pos]<='9')j->pos++;if(j->pos==p)return -1;}
            if(j->pos<j->len&&(j->text[j->pos]=='e'||j->text[j->pos]=='E')){j->pos++;if(j->pos<j->len&&(j->text[j->pos]=='+'||j->text[j->pos]=='-'))j->pos++;size_t p=j->pos;while(j->pos<j->len&&j->text[j->pos]>='0'&&j->text[j->pos]<='9')j->pos++;if(j->pos==p)return -1;}
        }
    }
    t->end=j->pos; t->next=j->n; return id;
}
static inline int jparse(Json *j, const char *s, size_t len) {
    memset(j,0,sizeof *j); if(!len || len>8u*1024u*1024u)return 0;
    j->text=malloc(len+1);j->cap=(int)(len+1<131072?len+1:131072);j->t=calloc((size_t)j->cap,sizeof *j->t);
    if(!j->text||!j->t){jfree(j);return 0;}memcpy(j->text,s,len);j->text[len]=0;j->len=len;
    if(jvalue(j,0)<0){jfree(j);return 0;}jspace(j);if(j->pos!=len){jfree(j);return 0;}return 1;
}
static inline int jeq(const Json *j,int i,const char *s) { return i>=0 && j->t[i].type=='"' && j->t[i].end-j->t[i].start==strlen(s)+2 && !memcmp(j->text+j->t[i].start+1,s,strlen(s)); }
static inline int jget(const Json *j,int obj,const char *key) {
    if(obj<0||j->t[obj].type!='{')return -1;
    for(int i=obj+1;i<j->t[obj].next;i=j->t[i+1].next)if(jeq(j,i,key))return i+1;
    return -1;
}
static inline int jint(const Json *j,int i,int *out) {
    if(i<0||j->t[i].type!='0')return 0;
    size_t p=j->t[i].start;int neg=0;unsigned v=0;
    if(j->text[p]=='-'){neg=1;p++;}for(;p<j->t[i].end;p++){char c=j->text[p];if(c<'0'||c>'9'||v>214748364u||(v==214748364u&&(unsigned)(c-'0')>7))return 0;v=v*10+(unsigned)(c-'0');}*out=neg?-(int)v:(int)v;return 1;
}
static inline int jnum(const Json *j,int obj,const char *key,int value){int v;return jint(j,jget(j,obj,key),&v)&&v==value;}
static inline int jtrue(const Json *j,int i){return i>=0&&j->t[i].type=='t';}
static inline int jstr(const Json *j,int i,char *out,size_t cap) {
    if(i<0||j->t[i].type!='"'||!cap)return 0;
    size_t n=0;
    for(size_t p=j->t[i].start+1;p+1<j->t[i].end;p++){
        unsigned char c=(unsigned char)j->text[p];
        if(c=='\\'){c=(unsigned char)j->text[++p];if(c=='u'){
            unsigned cp=0;for(int k=0;k<4;k++)cp=cp*16+(unsigned)jhex(j->text[++p]);
            if(cp>=0xd800&&cp<=0xdfff)return 0; /* IDs must not contain lone surrogates. */
            if(!cp)return 0;
            if(cp>=128){if(n+3>=cap)return 0;if(cp>=2048)out[n++]=(char)(0xe0|(cp>>12));out[n++]=(char)((cp>=2048?0x80:0xc0)|((cp>>6)&(cp>=2048?63:31)));out[n++]=(char)(0x80|(cp&63));continue;}c=(unsigned char)cp;
        }else if(c=='n')c='\n';else if(c=='r')c='\r';else if(c=='t')c='\t';else if(c=='b')c='\b';else if(c=='f')c='\f';}
        if(n+1>=cap)return 0;
        out[n++]=(char)c;
    }out[n]=0;return 1;
}
static inline void jraw(Buf *b,const Json *j,int i){if(i<0)b_str(b,"null");else b_add(b,j->text+j->t[i].start,j->t[i].end-j->t[i].start);}
static inline void jq(Buf *b,const char *s){b_str(b,"\"");b_json(b,s,strlen(s));b_str(b,"\"");}
#endif
