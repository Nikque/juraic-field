#define NOMINMAX
#include <windows.h>
#include "../play/memory/runtime14_win.h"
#include "../play/realgame_drive.h"
#include <cstdio>
using namespace play::realgame;
using namespace juraic;
static constexpr Cell RED=1,GREEN=2,BLUE=3,YELLOW=4,PURPLE=5;
static int checks=0,failures=0;
static void check(bool ok,const char* name){++checks;if(!ok){++failures;std::printf("FAIL %s\n",name);}}
struct Spy : ai::Agent {
    std::vector<ai::Observation> observations;
    void startRound(int,uint64_t) override {}
    uint8_t frame(const ai::Observation& o) override {observations.push_back(o);return 0;}
};
// (the round the follower follows: private, set as it follows the first picture of one, which the fixture has no picture for)
int& roundOf(Follower&);
template<auto Member> struct RoundOf { friend int& roundOf(Follower& f) { return f.*Member; } };
template struct RoundOf<&Follower::round>;
struct Fixture {
    Follower f;std::array<GameField,2> fields;
    Fixture(){
        f.tracker.frame=100;f.tracker.rounds=1;roundOf(f)=1;f.tracker.roundStart=0;f.tracker.fromStart=true;
        for(size_t s=0;s<2;++s){
            for(int y=0;y<12;++y)fields[s].f.set(0,y,Cell(1+y%5));
            fields[s].f.set(0,12,GREEN);fields[s].row14[0]=PURPLE;
            auto& t=f.tracker.side[s];t.clear=true;t.inHand=true;t.pairs=1;t.changedAt=80;t.spawnedAt=100;
            t.under=t.resting=Follower::shown(fields[s]);t.colors={RED,BLUE};t.pair.seen=true;t.pair.at=PairControl{};t.lastSeen=t.pair;
            f.model[s].known=true;f.model[s].core.field=t.under;f.model[s].core.field.f.set(0,12,YELLOW);f.model[s].core.field.row14[0]=RED;
            f.model[s].unsure=1;
        }
    }
    MemorySample14 sample(){
        MemorySample14 s;s.value.context.process.pid=77;s.value.context.process.creationTime=42;s.value.context.roundKnown=true;
        s.value.context.round=2;s.value.fields=fields;s.value.observedMs=1000;s.frame=100;s.roundStart=0;s.pairs={1,1};return s;
    }
};
// The driver of the pictures takes over: each side's base is made anew from the memory on its own.
static void testTakeoverBases() {
    const std::array<uint32_t,2> locked{0,0};
    const auto fieldsOf=[](Fixture& x){return std::array<const GameField*,2>{&x.fields[0],&x.fields[1]};};
    {
        // Own side: a light drawn over its top rows (not clear), the base unchanged; the other side's chain going on
        // (no pair in its hands, pieces above its base). The memory was read 9 frames before.
        Fixture a;a.f.tracker.frame=114;
        auto& own=a.f.tracker.side[0];own.clear=false;own.pair={};own.unclearAt=114;
        auto& other=a.f.tracker.side[1];other.inHand=false;other.loose=2;other.changedAt=113;
        const GameField otherBefore=a.f.model[1].core.field;
        check(!a.f.useMemoryFields(a.fields),"all or nothing: one side moving refuses both");
        check(a.f.useMemoryBases(fieldsOf(a),locked,{true,true},105)==1,"the side whose pair is in its hands is taken alone");
        check(a.f.model[0].core.field==a.fields[0] && a.f.model[0].unsure==0,"own base with its hidden rows from the memory");
        check(a.f.model[1].core.field==otherBefore,"the side without a pair in its hands kept");
    }
    {
        Fixture a;a.f.tracker.frame=130;
        check(a.f.useMemoryBases(fieldsOf(a),locked,{true,true},101)==3,"a read older than 100 ms, after the pairs appeared, taken");
    }
    {
        Fixture a;
        check(a.f.useMemoryBases(fieldsOf(a),locked,{true,true},99)==0,"a read before the pair in hand appeared refused");
        check(a.f.useMemoryBases(fieldsOf(a),{1,0},{true,true},105)==2,"a read after the own pair locked refused");
        check(std::string(a.f.memoryBaseRefused(0,&a.fields[0],1,true,105))=="the memory had locked the pair" && !a.f.memoryBaseRefused(1,&a.fields[1],0,true,105),
              "the reason a side is refused is told for the record");
        auto wrong=a.fields;wrong[1].f.set(1,0,RED);
        check(a.f.useMemoryBases({&a.fields[0],&wrong[1]},locked,{true,true},105)==1,"a side the screen shows otherwise refused alone");
        check(a.f.useMemoryBases({nullptr,&a.fields[1]},locked,{true,true},105)==2,"a seat not read refused alone");
        check(a.f.useMemoryBases(fieldsOf(a),locked,{false,true},105)==2,"a read in which the memory did not see the pair in the hands refused (its field may have it in the 13th and 14th rows)");
        a.f.model[0].followed=int(a.f.tracker.side[0].pairs)-1;
        check(a.f.useMemoryBases(fieldsOf(a),locked,{true,true},105)==2,"a read older than the lock the screen showed of the pair in the hands refused");
        a.f.model[0].followed=-1;
        a.f.model[0].known=false;
        check(a.f.useMemoryBases(fieldsOf(a),locked,{true,true},105)==2,"a side whose model is not known refused");
    }
    {
        // The memory had locked the own pair the screen still shows in the hands: its field is taken as the base of
        // the next pair, once that pair appears over what the screen shows the same.
        Fixture a;auto after=a.fields;after[0].f.set(1,0,RED);after[0].f.set(1,1,BLUE);after[0].row14[3]=YELLOW;
        check(a.f.useMemoryBases({&after[0],&a.fields[1]},{1,0},{true,true},105)==2,"a read after the own pair locked is not taken at once");
        auto& own=a.f.tracker.side[0];own.pairs=2;own.under=Follower::shown(after[0]);a.f.tracker.spawned[0]=true;
        check(a.f.takeMemoryBaseLate(0) && a.f.model[0].core.field==after[0],"the field of the pair locked taken as the next pair appears");
        Fixture b;auto other=b.fields;other[0].f.set(1,0,RED);
        b.f.useMemoryBases({&other[0],&b.fields[1]},{1,0},{true,true},105);
        auto& mine=b.f.tracker.side[0];mine.pairs=2;mine.under=Follower::shown(b.fields[0]);b.f.tracker.spawned[0]=true;
        const GameField kept=b.f.model[0].core.field;
        check(!b.f.takeMemoryBaseLate(0) && b.f.model[0].core.field==kept,"a field the screen shows otherwise as the next pair appears refused");
    }
    {
        // ... out of the last sample of the play by the memory: the opponent's pair had locked in it, a seat was not read.
        Fixture a;PrimarySample14 s;std::array<std::string,2> why;
        for(size_t k=0;k<2;++k){auto& seat=s.seat[k].emplace();seat.field=a.fields[k];seat.placed=true;seat.pose.operating=true;seat.pose.lockedPairs=k?1u:0u;}
        check(a.f.useMemorySample(s,105,why)==1 && a.f.model[0].core.field==a.fields[0],"the own base from the sample, the other side's not");
        check(why[0].empty() && why[1]=="the memory had locked the pair","the reason of each side");
        Fixture b;s.seat[1].reset();
        check(b.f.useMemorySample(s,105,why)==1 && why[1]=="seat not read","a sample that lacks a seat");
    }
    {
        Fixture a;auto odd=a.fields;odd[0].row14[2]=Cell(9);
        check(a.f.useMemoryBases({&odd[0],&odd[1]},locked,{true,true},105)==2,"a field with a cell of no kind refused");
    }
}
int main(){
    testTakeoverBases();
    Fixture a;auto s=a.sample();check(usableMemorySample14(s,a.f.tracker,1100,77),"fresh current base accepted");
    const auto logged=memoryFieldText14(a.fields[0]);
    check(std::count(logged.begin(),logged.end(),'\n')==14 && logged.substr(0,14)=="500000\n200000\n","memory record retains rows 14 and 13");
    auto bad=s;bad.value.context.process.pid++;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"other process refused");
    bad=s;bad.value.context.discoveryOnly=true;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"diagnostic discovery cannot authorize control even with matching current fields and round origin");
    check(!usableMemorySample14(s,a.f.tracker,1251,77),"sample expires");
    check(!usableMemorySample14(s,a.f.tracker,999,77),"future sample refused");
    bad=s;bad.roundStart++;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"other round refused");
    bad=s;bad.pairs[1]++;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"other own pair refused");
    bad=s;bad.pairs[0]++;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"other opponent pair refused");
    bad=s;bad.unseen[1]++;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"unseen pair mismatch refused");
    bad=s;bad.value.fields[0].f.set(1,0,GREEN);check(!usableMemorySample14(bad,a.f.tracker,1100,77),"changed opponent visible base refused");
    bad=s;bad.frame=101;check(!usableMemorySample14(bad,a.f.tracker,1100,77),"future image refused");
    a.f.tracker.frame=116;check(!usableMemorySample14(s,a.f.tracker,1100,77),"old image refused");a.f.tracker.frame=100;
    a.f.tracker.side[1].resting.f.set(1,0,RED);check(!usableMemorySample14(s,a.f.tracker,1100,77),"landing cannot become current pair base");
    a.f.tracker.side[1].resting=a.f.tracker.side[1].under;
    check(a.f.useMemoryFields(a.fields),"both full bases injected");
    check(a.f.memoryField(1) && a.f.model[1].core.field==a.fields[1] && a.f.model[0].core.field==a.fields[0],"both models keep 14 rows");
    check(a.f.model[0].unsure==0 && a.f.model[1].unsure==0,"confirmed hidden rows clear guesses");
    ai::Observation o;Player own;own.field=a.f.tracker.side[1].under;own.phase=Phase::Control;
    own.field.f.set(0,12,YELLOW);own.field.row14[0]=RED;
    a.f.observeAt(1,Rules{},own,100,o);
    check(o.player[1].field==a.fields[1] && o.player[0].field==a.fields[0],"AI receives full memory fields on both seats");
    auto future=own;future.phase=Phase::Next;future.moves=1;future.field.row14[0]=BLUE;
    a.f.observeAt(1,Rules{},future,101,o);
    check(o.player[1].field==future.field,"earlier memory cannot erase a newly placed hidden piece in the input engine");
    future.phase=Phase::Control;future.moves=2;a.f.observeAt(1,Rules{},future,101,o);
    check(o.player[1].field==future.field,"memory of previous pair cannot become an early future pair's base");
    Driver d;auto spy=std::make_unique<Spy>();auto* seen=spy.get();d.agent=std::move(spy);d.lag=2;
    d.tick(a.f,100);
    check(d.begunField()==a.fields[1],"driver begins with actual hidden rows");
    check(!seen->observations.empty() && seen->observations.front().player[1].field==a.fields[1],"driver agent plans using actual field");
    for(int seat=0;seat<2;++seat){
        a.f.model[seat].core.scoring.allClear=true;
        a.f.observeAt(1,Rules{},future,101,o);check(o.player[seat].scoring.allClear,"own or opponent pending all-clear bonus reaches the AI");
        check(a.f.useMemoryFields(a.fields),"field refresh with a pending all-clear bonus accepted");
        a.f.observeAt(1,Rules{},future,101,o);check(o.player[seat].scoring.allClear,"memory field refresh does not erase a pending all-clear bonus");
        a.f.model[seat].core.scoring.allClear=false;
        a.f.observeAt(1,Rules{},future,101,o);check(!o.player[seat].scoring.allClear,"consumed all-clear bonus is not retained by memory adoption");
    }
    check(d.lag==2,"memory does not pretend pad latency disappeared");
    a.fields[1].row14[0]=BLUE;check(a.f.useMemoryFields(a.fields),"new hidden-row correction accepted");
    ++a.f.tracker.frame;d.tick(a.f,101);
    check(d.begunField().row14[0]==BLUE,"driver updates old hidden-row history while same pair is in flight");
    a.f.clearMemoryFields();check(!a.f.memoryField(0) && !a.f.memoryField(1),"fallback revokes source flags");
    auto mismatch=a.fields;mismatch[1].f.set(1,0,GREEN);
    const auto before=a.f.model[0].core.field;
    check(!a.f.useMemoryFields(mismatch) && a.f.model[0].core.field==before && !a.f.memoryField(0),"reject both fields transactionally");
    a.f.tracker.side[0].clear=false;check(!a.f.useMemoryFields(a.fields),"animation suspends authority");
    a.f.reset();check(!a.f.memoryField(1) && a.f.memoryUpdates==0,"round reset drops memory authority");
    Fixture landed;landed.fields[1].f.set(1,0,RED);landed.f.tracker.side[1].resting=Follower::shown(landed.fields[1]);
    const auto ownBefore=landed.f.model[1].core.field;
    check(landed.f.useMemoryFields(landed.fields),"both resting fields accepted while one seat has just landed");
    check(landed.f.memoryField(0) && !landed.f.memoryField(1) && landed.f.memoryRestingField(1),"only current-pair base is offered to each driver");
    check(landed.f.model[1].core.field==ownBefore,"landed field never replaces the in-flight pair's base");
    auto wrong=landed.fields;wrong[0].f.set(2,0,RED);
    check(!landed.f.useMemoryFields(wrong) && !landed.f.memoryRestingField(0),"failed revalidation revokes previous authority");
    Fixture hidden;hidden.f.tracker.side[1].pair.childHidden=true;
    check(hidden.f.useMemoryFields(hidden.fields) && hidden.f.memoryRestingField(1) && !hidden.f.memoryField(1),
          "partly hidden pair does not prove an unlocked current-pair base");
    MemoryRuntime14 worker;worker.enabled(false);worker.start(L"",0);
    const auto begin=std::chrono::steady_clock::now();Reading reading;
    for(int i=0;i<650;++i)worker.submit(reading,i);
    const auto duration=std::chrono::steady_clock::now()-begin;
    check(duration<std::chrono::seconds(1),"capture submits without waiting for scans");
    check(!worker.sample(),"disabled worker never publishes");
    check(!worker.motion(),"disabled worker never publishes native motion");worker.stop();
    check(!worker.sample(),"stop revokes sample and joins worker");
    check(!worker.motion(),"stop also revokes and joins the independent motion worker");
    std::printf("memory driver integration: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
