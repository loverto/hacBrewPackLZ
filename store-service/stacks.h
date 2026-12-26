#pragma once
#include <switch.h>
// One real heap reservation only while probing/processing. libnx maps thread
// stacks with svcMapMemory, which cannot safely use an isolated transfer mapping.
Result startStackPool();
void stopStackPool();
Result createServiceThread(Thread*,ThreadFunc,void*,void*,size_t,int,int);
void waitServiceThread(Thread*);
Result closeServiceThread(Thread*);
