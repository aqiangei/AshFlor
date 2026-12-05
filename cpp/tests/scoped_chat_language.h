#pragma once

#include "client/ui/i18n.h"

namespace flix::testsupport {

// NetClient localizes incoming chat using process-wide UI state.
class ScopedChatLanguage {
public:
    explicit ScopedChatLanguage(ui::Language language) { ui::setLanguage(language); }
    ~ScopedChatLanguage() { ui::setLanguage(previous_); }
    ScopedChatLanguage(const ScopedChatLanguage&) = delete;
    ScopedChatLanguage& operator=(const ScopedChatLanguage&) = delete;

private:
    const ui::Language previous_ = ui::language();
};

} // namespace flix::testsupport
