#include "test.h"
#include "client/ui/friend_list_state.h"
using namespace flix;
TEST(guild_friend_list_distinguishes_loading_empty_and_typed_rows) {
    ui::FriendListState state;
    state.begin(10, 1, 3.0);
    CHECK(state.open); CHECK(!state.ready); CHECK(!state.empty);
    state.accept({net::ChatChannel::Global, "other", "好友列表为空。"});
    state.accept({net::ChatChannel::System, "System", "unrelated notification"});
    state.accept({net::ChatChannel::FriendEntry, "stale", "在线 · Lv.20"});
    CHECK(!state.ready); CHECK(state.rows.empty());
    state.accept({net::ChatChannel::System, "System", "好友列表为空。可右键聊天里的玩家名添加好友。"});
    CHECK(state.ready); CHECK(state.empty); CHECK(state.rows.empty());
    state.begin(20, 2, 8.0);
    state.accept({net::ChatChannel::System, "System", "好友 · 2/3 · 右键昵称可私聊或邀请组队 · /friend list 页码"});
    CHECK(state.ready); CHECK(!state.empty); CHECK_EQ(state.page, 2); CHECK_EQ(state.pages, 3);
    state.accept({net::ChatChannel::FriendEntry, "friend", "离线 · Lv.50"});
    state.accept({net::ChatChannel::Whisper, "intruder", "hello"});
    CHECK_EQ(state.rows.size(), std::size_t(1)); CHECK_EQ(state.rows[0].author, std::string("friend"));
    state.begin(22, 1, 10.0);
    CHECK(!state.timedOut(19.9)); CHECK(state.timedOut(20.0)); CHECK(!state.empty);
    state.accept({net::ChatChannel::System, "System", "好友 · 0/0 malformed"});
    CHECK(!state.ready);
}
