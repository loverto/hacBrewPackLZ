// Generated plaintext only. Run the production compressor, chunker, alignment
// buffer and NxWriter::write. The storage behind the final call is just RAM.
#include "core/console.h"
#include "core/ncaout.h"
#include "core/sys.h"
#include "pipe_trace.h"
#include "meter_server.h"
#include <cinttypes>
#include <map>
#include <set>

namespace hbp {
#include "aligned.inc"
enum Mode { Normal, Cancel, BrokenStream, Denied, NoTrace, Unarmed };
struct Image : DataSource {
    i64 length() const override { return 13LL<<20; }
    void read(i64 at, void* data, size_t n) override {
        assert(at>=0 && at+(i64)n<=length());
        auto p=static_cast<u8*>(data);
        // Deterministic, nonrepeating blocks, enough to fill a real chunk.
        for(size_t i=0;i<n;i+=8) {
            u64 x=u64(at+i)+1;
            x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
            x=(x^(x>>27))*0x94d049bb133111ebULL;
            x^=x>>31;
            std::memcpy(p+i,&x,std::min<size_t>(n-i,8));
        }
    }
};
hbp_meter::Reading reading(hbipc::Stage stage) {
    hbipc::Reply reply{};
    reply.status=hbipc::Running;
    reply.step=stage;
    meter_server::poll(reply);
    hbp_meter::Reading r;
    assert(hbp_meter::decode(reply,r) && r.stage==stage);
    return r;
}
struct Store {
    Bytes bytes;
    int calls=0;
    u64 accepted=0;
    Mode mode;
    explicit Store(Mode m):mode(m){}
    hbp_meter::Reading sample() const {
        const auto r=reading(mode==Unarmed?hbipc::Verify:hbipc::Install);
        if(mode==Unarmed)assert(r.kind==hbp_meter::None && !r.done && !r.total && !r.written);
        else assert(r.written==accepted);
        return r;
    }
};
Result ncmContentStorageWritePlaceHolder(Store* s,int*,u64 at,const u8* data,size_t n) {
    assert(!held);
    s->sample(); // The current request has not yet returned.
    if(!s->calls++)assert(at==(4<<20) && n==(4<<20));
    if(s->mode==Denied)return 0xbad2;
    if(s->bytes.size()<at+n)s->bytes.resize(at+n);
    std::memcpy(s->bytes.data()+at,data,n);
    s->accepted+=n; // Only successful RAM writes, independent of offsets and file size.
    return 0;
}
void check(Result rc,const char*) { if(rc)throw ToolError("storage refused"); }
struct StorageWriter : ContentWriter {
    Store* _storage;
    explicit StorageWriter(Store* s):_storage(s){}
    int _placeholder=0;
    i64 _size=32<<20, _end=0, _unflushed=0, FlushEvery=256<<20;
    std::string token() const override {return {};}
    void grow(i64) {std::abort();}
    void flushWrites() {std::abort();}
    void create() override {}
    void setSize(i64 n) override {assert(n==(i64)_storage->bytes.size());}
    void finishAs(const ContentId&) override {std::abort();}
    void holdAs(const ContentId&) override {std::abort();}
    #include "write.inc"
};
struct Stream : NcaStream {
    Store store;
    AlignedWriter writer;
    Bytes expected;
    explicit Stream(Mode mode):store(mode),writer(std::make_unique<StorageWriter>(&store)){}
    void write(const void* data,size_t size) override {
        if(store.mode==BrokenStream && size==(4<<20))throw ToolError("stream interrupted");
        auto p=static_cast<const u8*>(data);
        writer.write(expected.size(),p,size);
        store.sample();
        expected.insert(expected.end(),p,p+size);
    }
    void overwrite(i64,const void*,size_t) override {std::abort();}
    void readBack(i64,void*,size_t) override {std::abort();}
};
struct Observer : JobSink {
    Store& store;
    unsigned calls=0;
    i64 last=0;
    explicit Observer(Store& s):store(s){}
    void progress(const char* label,i64 done,i64 total,i64 output) override {
        assert(!strcmp(label,"Compressing the game data") && total==Image{}.length());
        assert(last<done && done<=total);
        last=done;
        #include "progress.inc"
        const auto r=store.sample();
        if(store.mode!=Unarmed)
            assert(r.kind==hbp_meter::CompressData && r.done==u64(done) && r.total==u64(total));
        if(!calls++) {
            assert(done==(6<<20) && output==(6<<20) && !store.calls);
            assert(!store.accepted && !r.written);
            printf("  first progress=%" PRId64 "/%" PRId64 " written=%" PRIu64 "\n",done,total,r.written);
            if(store.mode==Cancel)throw Cancelled();
        }
    }
};
bool event(const std::string& step) {
    std::string key=" step="+step+" ";
    auto at=logText.find(key);
    if(at==std::string::npos)return false;
    assert(logText.find(key,at+1)==std::string::npos);
    return true;
}
void test(Mode mode,Bytes& ordinary) {
    meter_server::reset();
    const auto initial=reading(hbipc::Verify);
    assert(initial.kind==hbp_meter::None && !initial.done && !initial.total && !initial.written);
    // Run the original unarmed path outside an install as the downstream control.
    if(mode!=Unarmed)meter_server::enter(hbipc::Install);
    logText.clear();
    failOpen=mode==NoTrace;
    Stream stream(mode);
    Observer observer(stream.store);
    setSink(&observer);
    if(mode!=Unarmed)pipe_trace::begin();
    try {
        auto image=std::make_shared<Image>();
        u8 dummy[32]{};
        NcaWriter writer(dummy,dummy,dummy,0);
        NcaBuilder chunker(writer,stream,0);
        Progress progress("Compressing the game data",image->length());
        chunker.addCompressed(0,image,65536,1,3,false,progress);
        stream.writer.setSize(stream.expected.size());
        assert(mode==Normal || mode==NoTrace || mode==Unarmed);
        assert(stream.store.bytes==stream.expected && stream.store.calls>=4);
    } catch(const Cancelled&) {
        assert(mode==Cancel && !stream.store.calls);
    } catch(const ToolError& e) {
        assert((mode==BrokenStream && !strcmp(e.what(),"stream interrupted") && !stream.store.calls)
            || (mode==Denied && !strcmp(e.what(),"storage refused") && stream.store.calls==1));
    }
    pipe_trace::end();
    setSink(nullptr);
    assert(!opened && !pipe_trace::pending.load());
    assert(bool(observer.calls)==(mode!=BrokenStream));
    if(mode==NoTrace || mode==Unarmed)assert(logText.empty());
    else {
        assert(event("writer-take") && event("chunk-ready") && event("first-batch"));
        assert(event("chunk-return")==(mode!=BrokenStream));
        assert(event("report-begin")==(mode!=BrokenStream));
        assert(event("report-return")==(mode==Normal || mode==Denied));
        assert(event("pipeline-joined")==(mode==Normal));
        assert(event("write-begin")==bool(stream.store.calls));
        assert(event("write-return")==bool(stream.store.calls));
        if(mode==Normal) {
            auto p=logText.find("step=report-return rc=00000000 pos=6291456 ");
            assert(p!=std::string::npos && p<logText.find("step=write-begin"));
            assert(logText.find("offset=4194304 bytes=4194304")!=std::string::npos);
        }
        if(mode==Denied)assert(logText.find("step=write-return rc=0000bad2")!=std::string::npos);
    }
    auto& store=stream.store;
    const auto end=store.sample();
    if(mode==BrokenStream)assert(end.kind==hbp_meter::None && !end.done && !end.total);
    else if(mode!=Unarmed)assert(end.kind==hbp_meter::CompressData && end.done==u64(observer.last));
    if(mode==Normal || mode==NoTrace || mode==Unarmed) {
        assert(store.accepted>0);
        if(mode==Unarmed)ordinary.swap(store.bytes);
        else assert(store.bytes==ordinary);
    } else assert(!store.accepted && store.bytes.empty());
    const char* names[]={"normal","cancel","broken-stream","denied","no-trace","unarmed-control"};
    printf("PASS flow %s reset=%" PRIu64 " callbacks=%u calls=%d accepted=%" PRIu64 " written=%" PRIu64 "\n",
           names[mode],initial.written,observer.calls,store.calls,store.accepted,end.written);
}
}
int main() {
    using namespace hbp;
    Bytes ordinary;
    for(auto m:{Unarmed,Normal,Cancel,BrokenStream,Denied,NoTrace,Normal})test(m,ordinary);
    puts("PASS: seven synthetic flows; all successful install outputs match the unarmed control byte for byte");
}
