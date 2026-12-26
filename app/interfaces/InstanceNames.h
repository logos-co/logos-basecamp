#pragma once
// The names that Basecamp's built-ins have in this session.
//
// The Runtime takes no other bytes under an instance name that it knows, so an update of Basecamp gives each changed
// built-in a new instance: `intents`, then `intents_g2`, and so on. The rest of Basecamp goes on to know a built-in by
// the name that it had first. This says which instance that is now, and which ones it was before. The launcher makes it
// from the session's configuration and gives it to the shell in its settings. No Qt: both use it.

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace logos::builtin {

class InstanceNames {
public:
    // A provider record that a former instance had. A grant names the record, not the instance.
    struct Provider {
        std::array<std::uint8_t, 32> contract{};
        std::string id;
    };
    struct Former {
        std::string instance;
        std::vector<Provider> providers;
    };
    struct Named {
        std::string first;
        std::string present;         // empty: this Basecamp does not have it
        std::vector<Former> former;  // the oldest first
    };

    InstanceNames() = default;
    explicit InstanceNames(std::vector<Named> all) : m_all(std::move(all)) {}

    const std::vector<Named>& all() const noexcept { return m_all; }

    // What the built-in that was first called `first` is called now. Any other name is its own.
    std::string present(std::string_view first) const
    {
        for (const Named& n : m_all) {
            if (n.first == first && !n.present.empty()) return n.present;
        }
        return std::string(first);
    }
    // The other way, for the present instance alone. A former one keeps its own name, so it is taken for nothing else.
    std::string first(std::string_view instance) const
    {
        for (const Named& n : m_all) {
            if (n.present == instance && !instance.empty()) return n.first;
        }
        return std::string(instance);
    }
    bool isFormer(std::string_view instance) const
    {
        return std::any_of(m_all.begin(), m_all.end(), [instance](const Named& n) {
            return std::any_of(n.former.begin(), n.former.end(),
                               [instance](const Former& f) { return f.instance == instance; });
        });
    }

private:
    std::vector<Named> m_all;
};

}  // namespace logos::builtin
