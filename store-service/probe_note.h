#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>

// Optional notification on a Running/Verify reply. Old clients ignore it.
// No IPC command, path, handle, permission or success result is added.
namespace probe_note {
constexpr uint64_t testId=0x01FFFFFFFFFFF000ULL;
constexpr char tag[]="HBP-test1:";
constexpr char digits[]="0123456789abcdef";
constexpr unsigned prefix=sizeof(tag)-1;
constexpr unsigned noteSize=prefix+32+1;
inline bool decode(const char* note,uint8_t (&id)[16]){
    if(std::memcmp(note,tag,prefix) || note[noteSize-1])return false;
    unsigned any=0;
    for(unsigned i=0;i<32;++i){
        auto digit=std::memchr(digits,note[prefix+i],16);
        if(!digit)return false;
        auto index=static_cast<const char*>(digit)-digits;
        if(!(i&1))id[i/2]=uint8_t(index<<4);
        else id[i/2]|=uint8_t(index);
        any|=unsigned(index);
    }
    return any!=0;
}
// One producer per lease. Only reset after joining the previous worker.
class Slot {
    enum State { Idle, Waiting, Sent, Closed };
    std::atomic<State> state{Idle};
    char note[noteSize]{};
public:
    void reset(){state.store(Idle);}
    bool publish(const uint8_t* id){
        if(state.load()!=Idle)return false;
        std::memcpy(note,tag,prefix);
        for(unsigned i=0;i<16;++i){
            note[prefix+2*i]=digits[id[i]>>4];
            note[prefix+2*i+1]=digits[id[i]&15];
        }
        state.store(Waiting);
        return true;
    }
    void poll(char* out){
        State old=Waiting;
        if(state.compare_exchange_strong(old,Sent))std::memcpy(out,note,noteSize);
        else if(old==Sent)close();
    }
    bool pending()const{auto s=state.load();return s==Waiting||s==Sent;}
    void close(){state.store(Closed);}
};
}
