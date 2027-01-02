#include "../play/memory/pagequery14_win.h"
#include <cstdio>
using namespace play::realgame;
static int checks=0,failures=0;
static void check(bool b,const char* name){++checks;if(!b){++failures;std::printf("FAIL %s\n",name);}}
int main(){
    // Only this test's own allocations are protected or filled, never another process's pages.
    FieldProcess p;p.pid=GetCurrentProcessId();p.imageBase=uint64_t(GetModuleHandleW(nullptr));p.image.ok=true;p.image.machine=0x8664;
    p.image.timeStamp=0x66a8c684;p.image.imageSize=0x6fd000;
    FILETIME c{},e{},k{},u{};GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u);p.creationTime=uint64_t(c.dwHighDateTime)<<32|c.dwLowDateTime;
    SYSTEM_INFO sys{};GetSystemInfo(&sys);const size_t page=sys.dwPageSize;
    auto* bytes=static_cast<uint8_t*>(VirtualAlloc(nullptr,page*4,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    if(!bytes)return 2;std::memset(bytes,37,page*4);
    PageQueryReader14 read;std::wstring error;check(read.open(p,error),"open read/query handle");
    check(read.granted()==0x1410,"exact read/query rights, no write/operation/injection/termination rights");
    uint8_t out[440]{};check(read.checked(uint64_t(bytes+page-100),out,sizeof out),"cross-page data read");
    check(std::all_of(std::begin(out),std::end(out),[](auto x){return x==37;}),"copied expected data");
    for(DWORD protection:{PAGE_READONLY,PAGE_EXECUTE_READWRITE,PAGE_READWRITE|PAGE_GUARD}){
        DWORD old=0;check(VirtualProtect(bytes+page,page,protection,&old)!=FALSE,"fixture changes own page protection");
        const auto copied=read.timing.copies;
        check(!read.checked(uint64_t(bytes+page-100),out,sizeof out) && copied==read.timing.copies,"unsafe second page rejected before copying any range");
        MEMORY_BASIC_INFORMATION m{};VirtualQuery(bytes+page,&m,sizeof m);
        check(m.Protect==protection,"guard/protection remains unchanged by query");
        check(VirtualProtect(bytes+page,page,PAGE_READWRITE,&old)!=FALSE,"fixture restores own data page");
    }
    check(read.checked(uint64_t(bytes),out,sizeof out),"fresh protection query recovers RW page");
    const auto copies=read.timing.copies;
    check(!read.checked(UINT64_MAX-40,out,sizeof out) && read.timing.copies==copies,"overflow rejected without copy");
    check(!read.checked(uint64_t(bytes),nullptr,440),"null destination rejected");
    check(!read.checked(uint64_t(bytes),out,0),"zero length rejected");
    check(!read.checked(uint64_t(bytes),out,65537),"oversized request rejected");
    for(DWORD flags:{PAGE_READWRITE|PAGE_NOCACHE,PAGE_READWRITE|PAGE_WRITECOMBINE}){
        auto* local=VirtualAlloc(nullptr,page,MEM_RESERVE|MEM_COMMIT,flags);
        check(local!=nullptr,"own uncached/write-combined fixture allocated");
        if(local){std::memset(local,37,page);const auto count=read.timing.copies;
            check(!read.checked(uint64_t(local),out,1) && read.timing.copies==count,"uncached/write-combined page rejected before copy");
            VirtualFree(local,0,MEM_RELEASE);}
    }
    // A nonresident untouched committed page cannot be certified; it must not be faulted in by copying.
    auto* untouched=VirtualAlloc(nullptr,page,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    const auto before=read.timing.copies;check(!read.checked(uint64_t(untouched),out,1) && read.timing.copies==before,"nonresident page rejected before access");
    VirtualFree(untouched,0,MEM_RELEASE);
    {
        // A long piece with a page that may not be read, one that is code, and pages never used: those are zeros, the
        // others are copied, and no page is brought in by it.
        const size_t pages=600;
        auto* part = static_cast<uint8_t*>(VirtualAlloc(nullptr, page * (pages + 1), MEM_RESERVE, PAGE_READWRITE));
        check(part != nullptr, "own long fixture allocated");
        if (!part) return 2;
        // Keep the next page reserved so an adjacent allocation cannot extend the readable range.
        if (!VirtualAlloc(part, page * pages, MEM_COMMIT, PAGE_READWRITE)) {
            VirtualFree(part, 0, MEM_RELEASE);
            return 2;
        }
        for(size_t i=0;i<pages;++i)if(i%7)std::memset(part+i*page,int(1+i%200),page);
        DWORD old=0;VirtualProtect(part+page*3,page,PAGE_EXECUTE_READWRITE,&old);VirtualProtect(part+page*300,page,PAGE_READONLY,&old);
        std::vector<uint8_t> copy(page*(pages-2)+50,uint8_t(255));
        check(read.present(uint64_t(part)+page-25,copy.data(),copy.size()),"a long piece is copied as far as it is there");
        bool right=true;
        for(size_t k=0;k<copy.size();++k){const size_t i=(page-25+k)/page;right=right && copy[k]==(i%7 && i!=3 && i!=300?uint8_t(1+i%200):uint8_t(0));}
        check(right,"... the pages that are data and in the working set, zeros for the others");
        std::fill(copy.begin(),copy.end(),uint8_t(255));
        check(read.resident(uint64_t(part)+page*301+5,copy.data(),page*6)==0,"... asked for whole, nothing of a piece with a page that is not there");
        for(size_t i=301;i<pages;++i)std::memset(part+i*page,int(1+i%200),page);
        const size_t tail = page * (pages - 301) - 5;
        std::vector<uint8_t> whole(page * (pages - 301) + 1);
        check(read.resident(uint64_t(part) + page * 301 + 5, whole.data(), tail) == tail &&
                  std::memcmp(whole.data(), part + page * 301 + 5, tail) == 0,
              "... and all of one that is there");
        check(read.resident(uint64_t(part)+page*301,whole.data(),page*(pages-301)+1)<=page*(pages-301),"... no further than the memory goes");
        PSAPI_WORKING_SET_EX_INFORMATION never{};never.VirtualAddress=part+page*7;
        check(QueryWorkingSetEx(GetCurrentProcess(),&never,sizeof never) && !never.VirtualAttributes.Valid,"... and a page never used is not brought in");
        check(!read.present(0,copy.data(),10) && !read.present(uint64_t(part),nullptr,10) && !read.present(uint64_t(part),copy.data(),0) && !read.present(UINT64_MAX-5,copy.data(),10),
              "... nothing is asked for nowhere");
        VirtualFree(part,0,MEM_RELEASE);
        check(read.present(uint64_t(part),copy.data(),page*2) && std::all_of(copy.begin(),copy.begin()+std::ptrdiff_t(page*2),[](auto x){return x==0;}),"... memory that is gone is zeros");
    }
    std::fill_n(out, sizeof out, uint8_t(37));
    read.present(UINT64_MAX - 5, out, 2);
    check(out[2] == 37, "the last partial page cannot overwrite the next byte");
    const auto identity=p;p.creationTime++;PageQueryReader14 other;
    check(!other.open(p,error),"wrong process creation identity rejected");
    p=identity;p.imageBase++;check(!other.open(p,error),"wrong module base identity rejected");
    p=identity;p.image.timeStamp++;check(!other.open(p,error),"unsupported image identity rejected");
    read.close();check(!read.checked(uint64_t(bytes),out,1) && !read.present(uint64_t(bytes),out,1),"closed handle rejected");
    VirtualFree(bytes,0,MEM_RELEASE);
    std::printf("page query: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
