#pragma once
#include <atomic>

// Six auxiliary stack slots total. Leave one for cancellation and two for
// the pipeline's mandatory reader/writer. File reads can nest parallelFor.
// Reservations are optional; no thread waits for a slot it might itself own.
namespace hbp_helpers {
class Budget {
    inline static std::atomic<unsigned> available{3};
    unsigned taken=0;
public:
    Budget()=default;
    Budget(const Budget&)=delete;
    Budget& operator=(const Budget&)=delete;
    int admit(int workers) noexcept {
        if (workers<=1) return workers;
        auto left=available.load();
        while (left) {
            unsigned want=unsigned(workers-1);
            if (want>left) want=left;
            if (available.compare_exchange_weak(left,left-want)) {
                taken+=want;
                return int(want)+1;
            }
        }
        return 1;
    }
    ~Budget(){if(taken) available.fetch_add(taken);}
};
}
