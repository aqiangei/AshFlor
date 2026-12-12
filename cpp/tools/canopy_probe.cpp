// Native diagnostic. Run from the staged build directory, optionally with "garden"
// to measure the same number of clients in the old world. "deep" starts each
// client in its guardian room. "route" walks the shortest grid path to it at
// 320 units/s, bypassing player input. No production database.
#include "tests/test.h"
#include "tests/server_harness.h"
#include "tests/render_rig.h"
#include "client/render/sprites.h"
#include "client/render/world_renderer.h"
#include <chrono>
#include <memory>
#include <array>
#include <algorithm>
using namespace flix;
using namespace flix::testsupport;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point start) {
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
static void stats(const char* what, std::vector<double> v) {
    std::sort(v.begin(),v.end());
    std::printf("%s n=%zu median=%.2f p95=%.2f p99=%.2f max=%.2f ms\n",what,v.size(),
        v[v.size()/2],v[v.size()*95/100],v[v.size()*99/100],v.back());
}
int main(int argc, char** argv) {
    const bool garden = argc>1 && std::string(argv[1])=="garden";
    const bool travel = argc>1 && std::string(argv[1])=="route";
    const bool deep = argc>1 && std::string(argv[1])=="deep";
    const char* ids[]={"canopy_grove","canopy_fen","canopy_ridge","canopy_reef","canopy_hollow","canopy_crown"};
    constexpr int N=6;
    const bool grove = argc>1 && std::string(argv[1])=="grove";
    if (grove) for (auto& id : ids) id="canopy_grove";
    const auto start=Clock::now();
    Harness h("canopy-perf",[](const std::string& p){
        for(int i=0;i<N;++i) seedUser(p,"tester"+std::to_string(i),"password7");
    },dataDir(),0);
    if(!h.ready) return 1;
    std::printf("boot %.1f ms maps=%zu\n",ms(start),h.server.worldMaps().maps().size());
    auto& world=h.server.world();
    auto clients=std::make_unique<NetClient[]>(N);
    Entity players[N];
    for(int i=0;i<N;++i) {
        auto& c=clients[i];
        auto name="tester"+std::to_string(i);
        if(!loginAs(h,c,name.c_str(),"password7")) return 2;
        c.joinGame(1920,1080,garden?"":ids[i],name,false);
        if(!h.stepUntil({&c},[&]{return c.status()==NetClient::Status::Playing;},200))return 3;
        players[i]=bodyNamed(world,name.c_str());
        if(players[i]==NULL_ENTITY)return 4;
        world.get<Health>(players[i]).invulnerableUntilMillis=1e9;
        auto* m=h.server.worldMaps().forRealm(world.get<Transform>(players[i]).realm);
        if(!m || m->id()!=(garden?"garden":ids[i]))return 5;
    }
    if (grove) {
        // Six separate encounters in one realm, including all five elites.
        constexpr int spots[N][2] = {{74,135},{18,110},{16,71},{135,71},{129,29},{76,17}};
        for (int i=0;i<N;++i) {
            auto& t=world.get<Transform>(players[i]);
            const auto e=h.server.terrain().realmExtent(t.realm);
            t.position={(spots[i][0]+.5)*e.x/152,(spots[i][1]+.5)*e.y/152};
        }
    }
    if (deep) {
        for (auto player: players) {
            auto& t=world.get<Transform>(player);
            const auto* m=h.server.worldMaps().forRealm(t.realm);
            for (const auto& e:m->elements()) if(e.isSingularBand()) t.position=e.centre();
        }
    }
    std::array<std::vector<Vec2>,N> paths;
    if (travel) for (int i=0; i<N; ++i) {
        const auto& t=world.get<Transform>(players[i]);
        const auto* map=h.server.worldMaps().forRealm(t.realm);
        const auto& terrain=h.server.terrain();
        const auto extent=terrain.realmExtent(t.realm);
        const int w=map->width(), hgt=map->height();
        auto centre=[&](int n){return Vec2{(n%w+.5)*extent.x/w,(n/w+.5)*extent.y/hgt};};
        auto cell=[&](Vec2 p){return int(p.y*hgt/extent.y)*w+int(p.x*w/extent.x);};
        std::vector<bool> portal(w*hgt);
        for (const auto& e:map->elements()) if(!e.targetMap.empty()) {
            const auto n=cell(e.centre());
            if(n>=0 && n<w*hgt)portal[n]=true;
        }
        int goal=-1;
        for (const auto& e:map->elements()) if(e.isSingularBand()) goal=cell(e.centre());
        std::vector<int> predecessor(w*hgt,-1), queue{cell(t.position)};
        const int startCell=queue.front();
        predecessor[startCell]=startCell;
        for (std::size_t n=0;n<queue.size();++n) {
            const int a=queue[n];
            for(int b:{a-1,a+1,a-w,a+w}){
                if(b<0 || b>=w*hgt || std::abs(a%w-b%w)>1 || portal[b] || predecessor[b]!=-1)continue;
                if(terrain.resolveWall(centre(b),kPlayerBaseRadius,t.realm).collided)continue;
                predecessor[b]=a;
                queue.push_back(b);
            }
        }
        if(goal<0 || predecessor[goal]<0)return 8;
        for(int a=goal;a!=startCell;a=predecessor[a])paths[i].push_back(centre(a));
        paths[i].push_back(centre(startCell));
        std::reverse(paths[i].begin(),paths[i].end());
    }
    std::vector<double> ticks,frames;
    std::array<int,N> seen{},gap{},worst{},peak{},samples{},bosses{};
    std::array<Entity,N> previousBoss{};
    const char* groveBoss[]={"","grove_queen","grove_colony","grove_huntsman","grove_weaver","canopy_1_4"};
    Query<MobTag,Transform,Health> mobs(world);
    mobs.without<Dead,Pet>();
    int maxLive=0;
    std::array<int,N> cleared{};
    std::vector<Entity> casualties;
    std::array<Vec2,N> anchor{};
    std::array<std::size_t,N> step{};
    for (int i=0;i<N;++i)anchor[i]=world.get<Transform>(players[i]).position;
    for(int k=0;k<(travel?5400:1300);++k) {
        if(travel) for(int i=0;i<N;++i){
            auto& t=world.get<Transform>(players[i]);
            if(h.server.worldMaps().forRealm(t.realm)->id()!=ids[i]) return 9;
            if(k>=100 && step[i]<paths[i].size()){
                const auto delta=paths[i][step[i]]-anchor[i];
                const double d=std::hypot(delta.x,delta.y);
                const double stride=320*net::kTickSeconds;
                if(d<=stride) anchor[i]=paths[i][step[i]++];
                else anchor[i]+=delta*(stride/d);
            }
            t.position=anchor[i];
        }
        h.server.serviceNetwork(0);
        h.clock+=net::kTickMillis;
        auto t=Clock::now();
        h.server.tick(h.clock);
        if(k>=100)ticks.push_back(ms(t));
        h.server.serviceNetwork(0);
        for(int i=0;i<N;++i)clients[i].poll(0);
        if(k%10!=0)continue;
        std::array<int,N> count{};
        int live=0;
        casualties.clear();
        mobs.each([&](Entity e, MobTag&, Transform& mob, Health& hp){
            ++live;
            for(int i=0;i<N;++i){
                auto& p=world.get<Transform>(players[i]);
                auto d=p.position-mob.position;
                if(p.realm==mob.realm && std::abs(d.x)<960 && std::abs(d.y)<540){
                    ++count[i];
                    if (world.has<MobType>(e) && world.get<MobType>(e).configIndex ==
                            content().mobIndex(grove?groveBoss[i]:"canopy_"+std::to_string(i+1)+"_4") && previousBoss[i]!=e) {
                        ++bosses[i];previousBoss[i]=e;
                    }
                    if(k>=100 && k%100==0 && !world.has<Dead>(e)){
                        ++cleared[i];
                        if (casualties.empty() || casualties.back()!=e) casualties.push_back(e);
                        continue;
                    }
                }
            }
        });
        // Structural ECS changes must happen after iteration. Mark the same
        // component that combat sets, so loot and respawn see actual deaths.
        for(auto e:casualties) world.add<Dead>(e);
        maxLive=std::max(maxLive,live);
        if(k>=100)for(int i=0;i<N;++i){
            ++samples[i];
            seen[i]+=count[i];
            peak[i]=std::max(peak[i],count[i]);
            gap[i]=count[i]?0:gap[i]+1;
            worst[i]=std::max(worst[i],gap[i]);
        }
    }
    if (travel) for(int i=0;i<N;++i)
        std::printf("route %s cells=%zu/%zu\n",ids[i],step[i],paths[i].size());
    stats("tick",ticks);
    std::printf("maxLive=%d\n",maxLive);
    if(!fontsReady()) return 6;
    SpriteCache sprites;
    if(!sprites.build(content(),dataDir()))return 7;
    WorldRenderer renderer;
    renderer.setSprites(&sprites);renderer.setContent(&content());
    renderer.setWorldMaps(&h.server.worldMaps());renderer.setTerrain(&h.server.terrain());
    Canvas canvas=Canvas::createVirtual(960,540);
    for(int i=0;i<N;++i) {
        std::printf("%s avg=%.2f peak=%d cleared=%d bosses=%d longestEmpty=%.1fs\n",garden?"garden":ids[i],
            double(seen[i])/samples[i],peak[i],cleared[i],bosses[i],worst[i]*.5);
        auto& view=clients[i].view();
        Vec2 at=world.get<Transform>(players[i]).position;
        Camera camera;camera.setViewport(960,540);camera.snapTo(at);
        for(int j=0;j<24;++j) {
            auto t=Clock::now();
            view.interpolate(h.clock+j*16,.016);
            renderer.draw(canvas,view,camera,at,h.clock+j*16);
            if(j>=4)frames.push_back(ms(t));
        }
        auto pixels=canvas.getImageData(0,0,960,540);
        std::ofstream file(std::string("frame-")+std::to_string(i)+".rgba",std::ios::binary);
        file.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());
    }
    stats("native960x540",frames);
}
