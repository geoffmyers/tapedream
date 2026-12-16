#include "WebBundle.h"

#include <BinaryData.h>

#include <algorithm>

namespace tdplugin {

namespace {
juce::String mimeTypeFor(const juce::String& path) {
    const auto ext = path.fromLastOccurrenceOf(".", false, false).toLowerCase();
    if (ext == "html" || ext == "htm") return "text/html";
    if (ext == "js" || ext == "mjs") return "text/javascript";
    if (ext == "css") return "text/css";
    if (ext == "json") return "application/json";
    if (ext == "svg") return "image/svg+xml";
    if (ext == "png") return "image/png";
    if (ext == "woff2") return "font/woff2";
    if (ext == "mid") return "audio/midi";
    return "application/octet-stream";
}
}  // namespace

WebBundle::WebBundle()
    : stream_(BinaryData::tapedream_web_zip, static_cast<size_t>(BinaryData::tapedream_web_zipSize), false), zip_(stream_) {}

const WebBundle& WebBundle::get() {
    static const WebBundle bundle;
    return bundle;
}

std::vector<std::byte> WebBundle::read(const juce::String& entry) const {
    const juce::ScopedLock sl(lock_);
    const int index = zip_.getIndexOfFileName(entry);
    if (index < 0) return {};
    std::unique_ptr<juce::InputStream> in(zip_.createStreamForEntry(index));
    if (in == nullptr) return {};
    juce::MemoryBlock block;
    in->readIntoMemoryBlock(block);
    const auto* p = static_cast<const std::byte*>(block.getData());
    return std::vector<std::byte>(p, p + block.getSize());
}

std::optional<juce::WebBrowserComponent::Resource> WebBundle::resource(const juce::String& path) const {
    juce::String entry = path.upToFirstOccurrenceOf("?", false, false).upToFirstOccurrenceOf("#", false, false);
    entry = entry.trimCharactersAtStart("/");
    if (entry.isEmpty()) entry = "index.html";
    if (entry.contains("..")) return std::nullopt;
    auto bytes = read(entry);
    if (bytes.empty()) return std::nullopt;
    return juce::WebBrowserComponent::Resource{std::move(bytes), mimeTypeFor(entry)};
}

juce::String WebBundle::text(const juce::String& entry) const {
    const auto bytes = read(entry);
    return juce::String::fromUTF8(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()));
}

std::vector<FactoryPreset> loadFactoryPresets(const WebBundle& bundle) {
    std::vector<FactoryPreset> out;
    juce::var index;
    if (juce::JSON::parse(bundle.text("presets/index.json"), index).failed()) return out;
    const auto* list = index["presets"].getArray();
    if (list == nullptr) return out;
    for (const juce::var& item : *list) {
        FactoryPreset f;
        f.file = item["file"].toString();
        f.name = item["name"].toString();
        f.group = item["group"].toString();
        f.category = item["category"].toString();
        const auto text = bundle.text("presets/" + f.file);
        if (text.isEmpty()) continue;
        const auto loaded = fromJson(text);
        if (loaded.error.isNotEmpty()) continue;
        f.values = loaded.values;
        if (f.name.isEmpty()) f.name = loaded.name;
        // Hosts show a flat program list: the prefix says which group a program is in (the order already groups them).
        const auto prefix = f.group == "Polyphonic" ? juce::String::fromUTF8("Poly \xC2\xB7 ")
                            : f.group == "Monophonic" ? juce::String::fromUTF8("Mono \xC2\xB7 ") : juce::String();
        f.programName = prefix + f.name;
        out.push_back(std::move(f));
    }
    // Init is the plugin's default state: program 0 (the index already lists it first; this keeps it so).
    std::stable_partition(out.begin(), out.end(), [](const FactoryPreset& p) { return p.file == "init.json"; });
    return out;
}

}  // namespace tdplugin
