#include "test.h"
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
using namespace flix;
TEST(avocado_title_and_jungle_centipede_description_keep_the_selected_language) {
    const auto before=ui::language();
    ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(std::string(ui::petalNameTr("avocado","Avocado")),std::string("牛油果"));
    CHECK_EQ(std::string(ui::petalNameZh("avocado")),std::string("牛油果"));
    for(auto id:{"jungle_centipede","jungle_centipede_body"})
        CHECK_EQ(std::string(ui::mobDescTr(id,"Jungle Centipede")),std::string("丛林蜈蚣。"));
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(std::string(ui::petalNameTr("avocado","Avocado")),std::string("Avocado"));
    CHECK_EQ(std::string(ui::mobDescTr("jungle_centipede","Jungle Centipede")),std::string("Jungle Centipede"));
    ui::setLanguage(before);
}
