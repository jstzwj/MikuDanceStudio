#include "mmeffect/host_object_cache.h"

#include <cstdio>
#include <vector>

namespace {

struct Geometry final : IUnknown {
    ULONG references = 1;
    int invalidCalls = 0;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override {
        if (!references)
            ++invalidCalls;
        return ++references;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        if (!references)
            ++invalidCalls;
        return --references;
    }
};

} // namespace

int main() {
    using mme::HostObject;
    using mme::HostObjectId;
    using mme::HostObjectKind;
    using mme::HostObjectSource;
    int failures = 0;
    const auto check = [&](bool ok, const char* message) {
        if (!ok) {
            std::fprintf(stderr, "%s\n", message);
            ++failures;
        }
    };

    Geometry model, accessory, replacement;
    mme::HostObjectCache cache;
    const HostObjectSource body{1, HostObjectKind::Model, 0, &model};
    const HostObjectSource prop{2, HostObjectKind::Accessory, 0, &accessory};
    const HostObjectSource reload{1, HostObjectKind::Model, 0, &replacement};
    int modelOrder = 1, accessoryOrder = 2;
    std::vector<HostObjectId> created, deleted;
    const auto sync = [&](const std::vector<HostObjectSource>& live) {
        created.clear();
        deleted.clear();
        cache.synchronize(live, [&](HostObjectId id) {
            check(!cache.find(id) && !cache.atOrder(1) && !cache.atOrder(2),
                  "stale objects are unreachable before the deletion callback");
            if (live.empty()) {
                check(cache.empty(), "batch deletion detaches all objects before any callback");
                check(id == 1 ? replacement.references == 2 : accessory.references == 2,
                      "geometry stays alive throughout its deletion callback");
            }
            check(created.empty(), "old objects are deleted before replacements register");
            deleted.push_back(id);
        }, [&](HostObject& object, int index) {
            check(cache.find(object.id) == &object && index == 0,
                  "the creation callback can resolve the newly registered object");
            check(object.materials.empty(), "new objects start with a fresh material table");
            if (object.geometry.Get() == &replacement && model.references)
                check(model.references == 1, "previous geometry released before replacement");
            created.push_back(object.id);
        }, [&](const HostObjectSource& source) {
            return source.kind == HostObjectKind::Model ? modelOrder : accessoryOrder;
        });
    };

    sync({{1, HostObjectKind::Model, 0, nullptr}, {2, HostObjectKind::Accessory, 0, nullptr}});
    check(cache.empty() && created.empty() && deleted.empty(), "defer incomplete geometry");
    sync({body, prop});
    check(created == std::vector<HostObjectId>{1, 2} && deleted.empty(),
          "register models before accessories");
    auto* retained = cache.find(1);
    retained->materials.resize(1);
    retained->materials.front().japaneseName = L"body";
    check(retained->material(0) && !retained->material(1) && !retained->material(-1),
          "material lookup rejects out-of-range and unset subsets");
    modelOrder = 2;
    accessoryOrder = 1;
    sync({body, prop});
    check(created.empty() && deleted.empty() && cache.find(1) == retained &&
              cache.atOrder(2) == retained && cache.atOrder(1) == cache.find(2) &&
              retained->material(0)->japaneseName == L"body",
          "reordering preserves object identity and material metadata");
    check(model.references == 2 && accessory.references == 2,
          "stable frames retain exactly one cache reference per geometry");

    accessoryOrder = 2;
    sync({body, prop});
    check(!cache.atOrder(1) && cache.atOrder(2) == cache.find(2),
          "the last entry for a shared order wins");

    // The previous stream binding survives an atomic PMM replacement.
    Microsoft::WRL::ComPtr<IUnknown> previousBinding(&model);
    model.Release();
    accessoryOrder = 1;
    sync({reload, prop});
    check(deleted == std::vector<HostObjectId>{1} && created == std::vector<HostObjectId>{1} &&
              cache.atOrder(2)->geometry.Get() == &replacement && replacement.references == 2 &&
              model.references == 1 && accessory.references == 2,
          "a reused host ID with different geometry triggers one replacement");
    previousBinding.Reset();
    sync({});
    check(deleted == std::vector<HostObjectId>{1, 2} && created.empty() &&
              replacement.references == 1 && accessory.references == 1,
          "batch removal releases both objects after their callbacks");
    sync({});
    check(deleted.empty(), "empty frames cannot repeat deletion");

    sync({reload, prop});
    check(created.size() == 2, "removed IDs can register again");
    sync({{1, HostObjectKind::Model, 0, nullptr}, prop});
    check(!cache.find(1) && !cache.material(1, 0) && deleted == std::vector<HostObjectId>{1} &&
              created.empty() && replacement.references == 1,
          "a missing buffer retires the old object until the resource is ready");

    constexpr HostObjectId otherId = (1ull << 32) | 2;
    const HostObjectSource sameLowBits{otherId, HostObjectKind::Model, 0, &replacement};
    accessoryOrder = -1;
    sync({sameLowBits, prop});
    check(created == std::vector<HostObjectId>{otherId} && deleted.empty() &&
              cache.atOrder(-1) == cache.find(2) && cache.atOrder(2) == cache.find(otherId) &&
              cache.find(otherId) != cache.find(2), "full host IDs and negative accessory orders");

    sync({{2, HostObjectKind::Model, 0, &accessory}});
    check(deleted == std::vector<HostObjectId>{otherId, 2} &&
              created == std::vector<HostObjectId>{2} && cache.find(2)->kind == HostObjectKind::Model,
          "a different object kind starts a new lifetime even with the same geometry");
    cache.clear();
    cache.clear();
    check(cache.empty() && !cache.find(2) && !cache.atOrder(2) && replacement.references == 1 &&
              accessory.references == 1 && !model.references && !model.invalidCalls &&
              !accessory.invalidCalls && !replacement.invalidCalls,
          "device teardown clears every index and releases each reference once");
    return failures ? 1 : 0;
}
