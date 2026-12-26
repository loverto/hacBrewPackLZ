// The real replaceTitle, InstallOutput, checkWritten, finishSwitch and rollback.
// No keys, game files or device APIs. Only the isolated host SimConsole.
#include <cassert>
#include <filesystem>
#include <fstream>
#include "host/sim_console.h"
#include "core/console.cpp"
#include "core/remote.h"
namespace hbp::remote {
// Linux host fixture must never consult the Windows transport.
std::vector<Peer> peers(bool){std::abort();}
}
using namespace hbp;
namespace fs=std::filesystem;

struct Card:SimConsole {
    using SimConsole::SimConsole;
    bool refuse=false;
    int attempts=0;
    void deletePlaceholder(Storage where,const std::string& token) override {
        ++attempts;
        if(refuse)throw ToolError("mock refusal");
        SimConsole::deletePlaceholder(where,token);
    }
};
std::string readFile(const std::string& path){
    std::ifstream f(path,std::ios::binary);assert(f.good());
    return std::string(std::istreambuf_iterator<char>(f),{});
}
void test(std::string mode){
    assert(fs::create_directory(mode));
    const std::string path=mode+"/journal",live=path+"/journal.txt";
    Keyset empty;
    Card card(mode,empty);
    ConvertOptions options;
    assert(options.checkResult);
    InstalledGame game;
    game.applicationId=(1ULL<<56) | (1ULL<<13); // synthetic, aligned application
    Bytes bytes(65536,0x3b);
    NcaInfo info;
    info.size=bytes.size();
    sha256(bytes.data(),bytes.size(),info.hash);
    ContentId id;memcpy(id.bytes,info.hash,16);
    const bool reused=mode=="reuse" || mode=="reuse-held";
    const bool held=mode=="held" || mode=="reuse-held";
    const auto dest=card.contentPath(Storage::Sd,id);
    if(reused)std::ofstream(dest,std::ios::binary).write((char*)bytes.data(),bytes.size());
    card.refuse=mode=="refusal";
    if(mode=="bad-data")card.setCardCorrupts(true);
    if(mode=="switch-error")card.refuseRecordsFrom(1);
    int checks=0,releases=0;
    bool ok=false;
    try {
        auto result=replaceTitle(card,path,game,game.applicationId,Cnmt::MetaApplication,0,options,Storage::Sd,
            [&](const ConvertOptions& own,InstallOutput& out){
                assert(own.checkResult && !own.holdInMemory);
                auto& stream=out.beginNca("synthetic",held?-1:info.size,".nca");
                stream.write(bytes.data(),bytes.size());
                if(mode=="refusal" || mode=="rollback" || mode=="draft"){
                    if(mode=="draft")std::ofstream(path+"/journal.new")<<"draft";
                    throw ToolError("injected write failure");
                }
                if(held){
                    Bytes got(bytes.size());
                    stream.readBack(0,got.data(),got.size());
                    assert(got==bytes);
                }
                out.endNca(info,".nca");
                out.key={game.applicationId,1,Cnmt::MetaApplication,0};
                out.installMeta=Bytes(8,0);
            },[&](const Journal& j){
                ++checks;
                assert(j.placeholders.empty() && j.kept.size()==size_t(reused));
                assert(j.newContents.size()==size_t(!reused));
                if(mode=="verify-error")throw ToolError("injected copy check failure");
            },[&]{++releases;});
        assert(result.after==info.size);ok=true;
    }catch(const ToolError&){assert(mode!="new" && !reused && !held);}
    assert(releases==1 && ok==(mode=="new" || reused || held));
    assert(checks==int(ok || mode=="verify-error" || mode=="switch-error"));
    const bool pending=mode=="refusal" || mode=="draft" || mode=="switch-error";
    assert(fs::exists(live)==pending && fs::exists(path+"/journal.new")==(mode=="draft"));
    assert(fs::exists(dest)==(ok || mode=="switch-error"));
    if(ok){
        const auto stored=readFile(dest);
        assert(stored.size()==bytes.size() && !memcmp(stored.data(),bytes.data(),stored.size()));
        assert(card.records(game.applicationId).size()==1);
    }
    assert(card.attempts==int(mode=="refusal" || mode=="rollback" || mode=="reuse"));
    const auto prior=pending?readFile(live):"";
    if(pending){
        Journal j;assert(Journal::parse(prior,j) && prior==j.text());
        assert((j.phase==Journal::Phase::Switching)==(mode=="switch-error"));
    }
    int calls=card.calls();
    try{Replacer(card,path).recover();assert(!pending);}catch(const ToolError&){assert(pending);}
    assert(calls==card.calls() && (pending?readFile(live)==prior:!fs::exists(live)));
    printf("PASS: SimConsole %s verified=%d journal-preserved=%d\n",mode.c_str(),int(ok),int(pending));
}
int main(){
    for(auto mode:{"new","held","reuse","reuse-held","bad-data","verify-error","rollback","refusal","draft","switch-error"})
        test(mode);
}
