#pragma once

#include <unknwn.h>
#include <wrl/client.h>

#include <list>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

struct MmhMaterialEntry {
    std::wstring toonPath;
    std::wstring japaneseName;
    std::wstring englishName;
};

namespace mme {

using HostObjectId = unsigned long long;
enum class HostObjectKind { Accessory, Model };

// The host owns these pointers for the duration of BeginScene. The slot index
// is only valid for this enumeration and can change when a project is edited.
struct HostObjectSource {
    HostObjectId id;
    HostObjectKind kind;
    int index;
    IUnknown* geometry;
};

struct HostObject {
    explicit HostObject(const HostObjectSource& source)
        : id(source.id), kind(source.kind), geometry(source.geometry) {}

    const HostObjectId id;
    const HostObjectKind kind;
    const Microsoft::WRL::ComPtr<IUnknown> geometry;
    std::string filename;
    std::vector<MmhMaterialEntry> materials;

    const MmhMaterialEntry* material(size_t index) const {
        return kind == HostObjectKind::Model && index < materials.size()
            ? &materials[index] : nullptr;
    }
};

class HostObjectCache {
public:
    HostObjectCache() = default;
    HostObjectCache(const HostObjectCache&) = delete;
    HostObjectCache& operator=(const HostObjectCache&) = delete;

    bool empty() const { return objects_.empty(); }

    HostObject* find(HostObjectId id) {
        auto it = byId_.find(id);
        return it == byId_.end() ? nullptr : it->second;
    }

    const MmhMaterialEntry* material(HostObjectId id, size_t index) const {
        auto it = byId_.find(id);
        return it == byId_.end() ? nullptr : it->second->material(index);
    }

    const HostObject* atOrder(int order) const {
        auto it = byOrder_.find(order);
        return it == byOrder_.end() ? nullptr : it->second;
    }

    // A reload can replace geometry without changing the host object's address.
    // Detach the whole batch before callbacks, retaining each filename and COM
    // reference until its own deletion notification has returned.
    template<class OnDelete, class OnCreate, class DrawOrder>
    void synchronize(const std::vector<HostObjectSource>& sources, OnDelete onDelete,
                     OnCreate onCreate, DrawOrder drawOrder) {
        byOrder_.clear();
        auto retired = detachStale(sources);
        while (!retired.empty()) {
            onDelete(retired.front().id);
            retired.pop_front();
        }

        for (const auto& source : sources) {
            if (!source.id || !source.geometry || find(source.id))
                continue;
            auto& object = objects_.emplace_front(source);
            byId_.emplace(object.id, &object);
            onCreate(object, source.index);
        }
        for (const auto& source : sources) {
            if (const auto* object = find(source.id))
                byOrder_[drawOrder(source)] = object;
        }
    }

    void clear() {
        byOrder_.clear();
        byId_.clear();
        objects_.clear();
    }

private:
    struct Entry : HostObject {
        using HostObject::HostObject;
        bool present = false;
    };

    std::list<Entry> detachStale(const std::vector<HostObjectSource>& sources) {
        for (const auto& source : sources) {
            auto it = byId_.find(source.id);
            if (it == byId_.end())
                continue;
            auto& object = *it->second;
            object.present = object.kind == source.kind &&
                             object.geometry.Get() == source.geometry;
        }

        std::list<Entry> retired;
        for (auto it = objects_.begin(); it != objects_.end();) {
            auto current = it++;
            if (current->present) {
                current->present = false;
            } else {
                byId_.erase(current->id);
                retired.splice(retired.end(), objects_, current);
            }
        }
        return retired;
    }

    // Newest first. ModelData borrows the filename, so entries must stay put.
    std::list<Entry> objects_;
    std::unordered_map<HostObjectId, Entry*> byId_;
    std::map<int, const HostObject*> byOrder_;
};

} // namespace mme
