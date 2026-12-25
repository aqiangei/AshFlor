#include "test.h"
#include "test_data.h"
#include "client/net_client.h"
#include "shared/game/config.h"
namespace flix {
bool galleryUniqueAvailable(std::uint16_t);
bool guildCanInvite(const GuildState::Member&,bool,const SquadState&);
}
using namespace flix;
TEST(hb_gallery_unique) {
    std::string err;
    CHECK(loadContent(testsupport::dataDir(),err));
    const auto& c = content();
    CHECK(!galleryUniqueAvailable(kInvalidIndex));
    CHECK(galleryUniqueAvailable(c.petalIndex("mjolnir")));
    CHECK(galleryUniqueAvailable(c.petalIndex("rose")));
    CHECK(c.petalIndex("bubble_egg") == kInvalidIndex);
    for (unsigned i=0;i<c.petalCount();++i) {
        const auto& p=c.petal(i);
        CHECK(galleryUniqueAvailable(i)==(!p.isAdminPetal && p.id!="timed_mjolnir" && p.id!="fragment"));
    }
}
TEST(hb_guild_invite) {
    GuildState::Member m;
    m.name="Test";
    SquadState s;
    CHECK(!guildCanInvite(m,false,s));
    m.online=true;
    CHECK(!guildCanInvite(m,true,s));
    CHECK(guildCanInvite(m,false,s));
    s.inSquad=true;
    s.members.push_back({"test","Other"});
    CHECK(!guildCanInvite(m,false,s));
    s.members.back().bot=true;
    CHECK(guildCanInvite(m,false,s));
    s.members.back()={"Other","Test"};
    CHECK(guildCanInvite(m,false,s));
    m.sameShard=false;
    CHECK(!guildCanInvite(m,false,s));
}
#include "client/ui/menu_widgets.h"
TEST(hb_honey_fields) {
    std::string err;
    CHECK(loadContent(testsupport::dataDir(),err));
    for (auto name: {"hel_honey","irey","honey","magic_honey"})
        for(auto r:{Rarity::Common,Rarity::Super,Rarity::Unique,Rarity::PermanentHyper,Rarity::Ascendant,Rarity::Zenith}) {
            bool found=false;
            for (const auto& l: ui::petalTooltipLines(content().petalIndex(name),r,{},1.0))
                found |= l.text.find("twice the bait")!=std::string::npos || l.text.find("诱饵半径的 2 倍")!=std::string::npos;
            CHECK(found==(std::string(name)=="hel_honey" || std::string(name)=="irey"));
        }
}
