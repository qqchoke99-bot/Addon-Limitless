#include <ostream>
#include "doctest/doctest.h"
#include "debug/InventoryWatch.h"
#include <thread>
using namespace tacz::debug::invwatch;

TEST_CASE("invwatch stable byte hash preserves types and values") {
    CHECK(stableHash("{a:1,b:2}")==stableHash("{a:1,b:2}"));
    CHECK(stableHash("{a:1}")!=stableHash("{a:1b}"));
    CHECK(stableHash("{a:1}")!=stableHash("{a:2}"));
    CHECK(stableHash("")==14695981039346656037ull);
}
TEST_CASE("invwatch rate cap and suppression survive window rollover") {
    RateLimit limit;
    for (unsigned i=0;i<RateLimit::LinesPerSecond-1;++i) CHECK(limit.allow(1));
    CHECK_FALSE(limit.allow(1)); CHECK_FALSE(limit.allow(1));
    CHECK(limit.allow(2)); CHECK(limit.takeSuppressed()==2); CHECK(limit.takeSuppressed()==0);
}
TEST_CASE("invwatch revision counts every notification including equal values and unknown slots") {
    Revisions r; CHECK(r.next(0)==1); CHECK(r.next(0)==2); CHECK(r.next(1)==1);
    CHECK(r.next(-1)==1); CHECK(r.next(256)==2);
    r.values[0]=UINT64_MAX; CHECK(r.next(0)==UINT64_MAX);
}
TEST_CASE("invwatch write scopes restore nested context and isolate threads") {
    CHECK(writeMark.depth==0);
    { ModWriteScope outer("heat",2); CHECK(writeMark.depth==1);
      { ModWriteScope inner("ammo",4); CHECK(std::string_view(writeMark.reason)=="ammo"); CHECK(writeMark.slot==4); }
      CHECK(std::string_view(writeMark.reason)=="heat"); CHECK(writeMark.slot==2);
      std::thread thread([] { CHECK(writeMark.depth==0); ModWriteScope local("thread",8); CHECK(writeMark.slot==8); }); thread.join();
      CHECK(writeMark.slot==2);
    }
    CHECK(writeMark.depth==0); CHECK(std::string_view(writeMark.reason)=="none");
}
TEST_CASE("invwatch registry deduplicates stable listeners and clears before owner destruction") {
    struct FakeContainer { unsigned added=0,removed=0; } container;
    struct Binding {
        FakeContainer& c; explicit Binding(FakeContainer& c):c(c) { ++c.added; }
        ~Binding() { ++c.removed; }
    };
    { Registry<int,Binding> registry;
      auto factory=[&] { return std::make_unique<Binding>(container); };
      auto* first=&registry.attach(1,factory); CHECK(&registry.attach(1,factory)==first); CHECK(container.added==1);
      for (int i=2;i<100;++i) registry.attach(i,factory);
      CHECK(registry.find(1)==first); registry.detach(1); CHECK(container.removed==1);
      registry.clear(); CHECK(registry.size()==0); CHECK(container.added==container.removed);
      registry.attach(1,factory);
    }
    CHECK(container.added==container.removed);
}
TEST_CASE("invwatch publisher expiry prevents touching destroyed containers") {
    Lifetime lifetime;
    CHECK(lifetime.retire()); CHECK_FALSE(lifetime.retire());
    unsigned removes=0;
    Lifetime expired;
    expired.live=false; // SubscriptionContext destruction when publisher disappears
    if (expired.retire()) ++removes;
    CHECK(removes==0);
    Lifetime replacement;
    CHECK(replacement.live.load()); CHECK(replacement.retire()); CHECK_FALSE(replacement.live.load());
}
TEST_CASE("invwatch write scope restores context during unwinding") {
    try { ModWriteScope scope("throwing-setter",7); throw 1; } catch (int) {}
    CHECK(writeMark.depth==0); CHECK(writeMark.slot==-1);
}
