#pragma once
// Diagnose only: presence, journal integrity and installed SD metadata. This is
// deliberately NOT a general recovery parser or authority to mutate anything.
#include <switch.h>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace prior_job {
using View=std::string_view;
inline constexpr char path[FS_MAX_PATH]="/switch/tsnx-install-work/journal/journal.txt";
inline constexpr char draft[FS_MAX_PATH]="/switch/tsnx-install-work/journal/journal.new";
inline constexpr char blocked[]="HBP run2: prior transaction unresolved; review required. No new job started.";
inline constexpr char mismatch[]="HBP run2: prior Writing; old SD metadata or sizes unconfirmed. No new job started.";
inline bool absent(FsFileSystem* card,const char* name) noexcept {
    FsDirEntryType type{};
    return card && fsFsGetEntryType(card,name,&type)==MAKERESULT(2,1);
}
// An interrupted commit can outlive both journal files. Check sibling jobs
// too: a remote download or an already staged job need not use local::resume.
inline bool noPending(FsFileSystem* card,bool allowMissingRoot) noexcept {
    if(!card)return false;
    static constexpr char root[FS_MAX_PATH]="/switch/tsnx-install-staging";
    FsDir dir{};
    const Result rc=fsFsOpenDirectory(card,root,FsDirOpenMode_ReadDirs,&dir);
    if(R_FAILED(rc))return allowMissingRoot && rc==MAKERESULT(2,1);
    struct Close {FsDir* d;~Close(){fsDirClose(d);}} close{&dir};
    for(unsigned i=0;i<=2048;++i){
        FsDirectoryEntry entry{};
        s64 n=0;
        if(R_FAILED(fsDirRead(&dir,&n,1,&entry)))return false;
        if(n==0)return true;
        if(n!=1 || i==2048 || entry.type!=FsDirEntryType_Dir)return false;
        const auto len=strnlen(entry.name,sizeof entry.name);
        if(len==sizeof entry.name)return false;
        if(len!=32 || View(entry.name,len).find_first_not_of("0123456789abcdefABCDEF")!=View::npos)continue;
        char mark[FS_MAX_PATH]{};
        const int size=std::snprintf(mark,sizeof mark,"%s/%s/committing",root,entry.name);
        if(size<=0 || size>=int(sizeof mark) || !absent(card,mark))return false;
    }
    return false;
}
inline bool vacant(FsFileSystem* card) noexcept {
    return absent(card,draft) && absent(card,path) && noPending(card,false);
}
struct Record {
    NcmContentMetaKey key{};
    NcmPlaceHolderId placeholder{};
    static constexpr int limit=32;
    NcmContentId ids[limit]{};
    int n=0;
};
inline bool take(View& v,View prefix) noexcept {
    if (v.substr(0,prefix.size())!=prefix) return false;
    v.remove_prefix(prefix.size());
    return true;
}
template<class T> bool number(View& v,T& value,int base,int digits=0) noexcept {
    const char* p=v.data();
    const auto end=p+v.size();
    auto r=std::from_chars(p,end,value,base);
    if (r.ec!=std::errc() || (digits && r.ptr-p!=digits)) return false;
    v.remove_prefix(size_t(r.ptr-p));
    return true;
}
template<size_t N> bool hex(View& v,u8 (&bytes)[N]) noexcept {
    if(v.size()<N*2)return false;
    for(auto& b:bytes) {
        auto r=std::from_chars(v.data(),v.data()+2,b,16);
        if (r.ec!=std::errc() || r.ptr!=v.data()+2) return false;
        v.remove_prefix(2);
    }
    return true;
}
inline bool parse(View v,Record& out) noexcept {
    const auto start=v.data();
    u64 app=0;
    Record r{};
    if (!take(v,"phase 0\napp ") || !number(v,app,16,16) || (app>>56)!=1 || (app&0x1fff) ||
        !take(v,"\nstorage 5\nplaceholder ") || !hex(v,r.placeholder.uuid.uuid) ||
        !take(v,"\noldmeta ") || !number(v,r.key.id,16,16) || app!=r.key.id ||
        !take(v," ") || !number(v,r.key.version,10) || !take(v," 128 0 5\n")) return false;
    r.key.type=128;
    while (take(v,"oldcontent ")) {
        if(r.n>=Record::limit || !hex(v,r.ids[r.n].c) || !take(v,"\n"))return false;
        for(int i=0;i<r.n;++i)if(!std::memcmp(r.ids[i].c,r.ids[r.n].c,16))return false;
        ++r.n;
    }
    const size_t length=size_t(v.data()-start);
    u8 expected[32]{}, actual[32]{};
    if(!r.n || !take(v,"check ") || !hex(v,expected) || v!="\n")return false;
    sha256CalculateHash(actual,start,length);
    if(std::memcmp(actual,expected,32))return false;
    out=r;
    return true;
}
inline bool matches(const Record& r,NcmContentStorage* cs,NcmContentMetaDatabase* db) noexcept {
    bool has=false;
    if (R_FAILED(ncmContentMetaDatabaseHas(db,&has,&r.key)) || !has)return false;
    NcmContentInfo infos[Record::limit+1]{};
    s32 got=0;
    if(R_FAILED(ncmContentMetaDatabaseListContentInfo(db,&got,infos,Record::limit+1,&r.key,0)) ||
       got!=r.n || got<=0 || got>Record::limit)return false;
    bool seen[Record::limit]{};
    for(int i=0;i<got;++i){
        auto& c=infos[i];
        int j=0;
        while(j<r.n && std::memcmp(c.content_id.c,r.ids[j].c,16))++j;
        if(j==r.n || seen[j])return false;
        seen[j]=true;
        u64 expected=0;
        ncmContentInfoSizeToU64(&c,&expected);
        s64 stored=0;
        has=false;
        if(!expected || R_FAILED(ncmContentStorageHas(cs,&has,&c.content_id)) || !has ||
           R_FAILED(ncmContentStorageGetSizeFromContentId(cs,&stored,&c.content_id)) ||
           stored<=0 || u64(stored)!=expected) return false;
    }
    return true;
}
inline const char* review(FsFileSystem* card,NcmContentStorage* cs,NcmContentMetaDatabase* db) noexcept {
    if(!absent(card,draft))return blocked;
    if(absent(card,path))return noPending(card,true)?nullptr:blocked;
    FsFile file{};
    if(R_FAILED(fsFsOpenFile(card,path,FsOpenMode_Read,&file)))return blocked;
    char buf[4096]{};
    s64 n=0;
    u64 got=0;
    const bool read=R_SUCCEEDED(fsFileGetSize(&file,&n)) && n>0 && u64(n)<=sizeof buf &&
        R_SUCCEEDED(fsFileRead(&file,0,buf,u64(n),FsReadOption_None,&got)) && got==u64(n);
    fsFileClose(&file);
    Record old{};
    if(!read || !parse(View(buf,size_t(n)),old))return blocked;
    if(!matches(old,cs,db))return mismatch;
    bool exists=false;
    if(R_FAILED(ncmContentStorageHasPlaceHolder(cs,&exists,&old.placeholder)))return blocked;
    return exists ?
        "HBP run2: prior Writing; old SD IDs and sizes match; placeholder present. No new job started." :
        "HBP run2: prior Writing; old SD IDs and sizes match; placeholder absent. No new job started.";
}
}
