#pragma once
#include <cstdint>
#include <unordered_map>
#include <utility>

namespace doom {
// One producer per resolved color image. The intermediate images are names,
// not owners. Old names stop resolving when the producer is overwritten.
template<class Image, class Data> class Frames {
public:
    struct Key {
        Image root{};
        uint64_t sequence{};
        bool operator==(const Key&) const = default;
    };
    struct Entry {
        Key key;
        Data data;
    };
private:
    std::unordered_map<Image,Entry> owners;
    std::unordered_map<Image,Key> names;
    uint64_t sequence{}, consumed{};
    bool gap=true;
public:
    uint64_t latest() const { return sequence; }
    Key publish(Image image, Data data) {
        if (!image) return {};
        Key key{image,++sequence};
        owners.insert_or_assign(image,Entry{key,std::move(data)});
        names[image]=key;
        return key;
    }
    const Entry* find(Image image) const {
        auto n=names.find(image);
        if (n==names.end() || n->second.sequence<=consumed) return nullptr;
        auto root=owners.find(n->second.root);
        if (root==owners.end() || root->second.key!=n->second) return nullptr;
        return &root->second;
    }
    void write(Image image) {
        names.erase(image);
        owners.erase(image);
    }
    void pass(Image src, Image dst) {
        if (!dst || src==dst) return;
        auto input=find(src);
        Key key=input?input->key:Key{};
        write(dst);
        if(key.sequence) names[dst]=key;
    }
    bool needsReset(const Key& k) const {return gap || k.sequence!=consumed+1;}
    bool finish(const Key& k) {
        const Entry* e=find(k.root);
        if (!e || e->key!=k) return false;
        consumed=k.sequence;
        gap=false;
        return true;
    }
    void discontinuity() {gap=true;}
    void clear() {
        names.clear();
        owners.clear();
        consumed=sequence;
        gap=true;
    }
};
}
