#include "test.h"
#include "client/ui/content_i18n.h"
#include "client/ui/i18n.h"
using namespace flix;
TEST(avocado_title_and_jungle_centipede_description_keep_the_selected_language) {
    const auto before=ui::language();
    ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(std::string(ui::petalNameTr("avocado","Avocado")),std::string("牛油果"));
    CHECK(std::string(ui::petalDescTr("avocado", "Avocado")).find("牛油果装备在主栏且未破损时") != std::string::npos);
    CHECK_EQ(std::string(ui::petalNameZh("avocado")),std::string("牛油果"));
    CHECK_EQ(std::string(ui::mobDescTr("jungle_centipede", "Jungle Centipede")),
             std::string("在丛林中追赶花朵，身后拖着多节身体。"));
    CHECK_EQ(std::string(ui::mobDescTr("jungle_centipede_body", "Jungle Centipede")),
             std::string("丛林蜈蚣的一节身体，跟随前一节移动。"));
    ui::setLanguage(ui::Language::En);
    CHECK_EQ(std::string(ui::petalNameTr("avocado","Avocado")),std::string("Avocado"));
    CHECK_EQ(std::string(ui::mobDescTr("jungle_centipede","Jungle Centipede")),std::string("Jungle Centipede"));
    ui::setLanguage(before);
}

TEST(silverfish_gallery_explains_the_bag_in_both_languages) {
    const auto before = ui::language();
    ui::setLanguage(ui::Language::Zh);
    CHECK_EQ(std::string(ui::mobNameTr("silverfish", "Silverfish")), std::string("蠹鱼"));
    CHECK(std::string(ui::mobDescTr("silverfish", "Silverfish")).find("垃圾袋") != std::string::npos);
    ui::setLanguage(ui::Language::En);
    CHECK(std::string(ui::mobDescTr("silverfish", "Silverfish")).find("garbage bag") != std::string::npos);
    ui::setLanguage(before);
}
