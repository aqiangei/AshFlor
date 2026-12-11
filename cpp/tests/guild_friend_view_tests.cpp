#include "test.h"
#include "server_harness.h"
#include "client/ui/friend_list_state.h"
using namespace flix;
using namespace flix::testsupport;
TEST(guild_friend_view_reads_empty_and_populated_real_server_replies) {
    Harness h("guild-friend-view", [](const std::string& path) {
        seedUser(path,"viewer","password7"); seedUser(path,"peer","password7");
    });
    CHECK(h.ready); if(!h.ready)return;
    NetClient viewer,peer;
    CHECK(loginAs(h,viewer,"viewer","password7"));
    CHECK(loginAs(h,peer,"peer","password7"));
    ui::FriendListState list;
    list.request(viewer,1,0);
    CHECK(h.stepUntil({&viewer,&peer},[&]{list.update(viewer);return list.ready;}));
    CHECK(list.empty); CHECK(list.rows.empty());
    const auto saw=[](const NetClient& net,const std::string& text){
        return std::any_of(net.chat().begin(),net.chat().end(),[&](const ChatLine& line){return line.text.find(text)!=std::string::npos;});
    };
    viewer.sendChat("/friend add peer");
    CHECK(h.stepUntil({&viewer,&peer},[&]{return saw(peer,"/friend accept viewer");}));
    peer.sendChat("/friend accept viewer");
    CHECK(h.stepUntil({&viewer,&peer},[&]{return saw(peer,"好友设置已更新");}));
    list.request(viewer,1,1);
    CHECK(h.stepUntil({&viewer,&peer},[&]{list.update(viewer);return list.ready&&!list.rows.empty();}));
    CHECK(!list.empty); CHECK_EQ(list.rows.size(),std::size_t(1));
    if(!list.rows.empty()) {CHECK_EQ(list.rows[0].author,std::string("peer"));CHECK(list.rows[0].text.find("在线")!=std::string::npos);}
}
