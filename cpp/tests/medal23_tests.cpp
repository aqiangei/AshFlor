#include "test.h"
#include "shared/game/achievements.h"
#include <string>
namespace flix { std::string medalListTitle(int, bool, bool); }
using namespace flix;
TEST(medal23_all_titles) {
    int hidden=0;
    for(int i=0; i<kAchievementCount; ++i) {
        const auto& a=kAchievements[i];
        hidden+=a.secret;
        for (bool zh:{true,false}) {
            const std::string title=zh?medalNames[i]:a.name;
            CHECK(medalListTitle(i,false,zh)==(a.secret?(zh?"隐藏成就":"Hidden medal"):title));
            CHECK(medalListTitle(i,true,zh)==(a.secret?(zh?"【隐藏】":"[Hidden] ")+title:title));
        }
    }
    CHECK(hidden>0);
}
