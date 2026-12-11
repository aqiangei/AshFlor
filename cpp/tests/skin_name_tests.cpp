#include "test.h"
#include "shared/game/skin_format.h"
using namespace flix;

TEST(skin_name_preserves_chinese_and_exclamation_without_splitting_utf8) {
    CHECK_EQ(sanitizeSkinName("樱花!"), std::string("樱花!"));
    CHECK_EQ(sanitizeSkinName("樱花！"), std::string("樱花！"));
    CHECK_EQ(sanitizeSkinName("  Rose   中文!  "), std::string("Rose 中文!"));
    CHECK_EQ(sanitizeSkinName(std::string(23, 'a') + "！"), std::string(23, 'a'));
    CHECK_EQ(sanitizeSkinName(std::string(23, 'a') + "!"), std::string(23, 'a') + "!");
    CHECK_EQ(sanitizeSkinName("一二三四五六七八九"), std::string("一二三四五六七八"));
    CHECK_EQ(sanitizeSkinName(std::string("花") + char(0xe4) + char(0xb8)), std::string("花"));
    CHECK_EQ(sanitizeSkinName("<script>花</script>"), std::string("script花script"));
}
