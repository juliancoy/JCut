#pragma once
#include "white_balance_stabilization_types.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <unistd.h>
namespace jcut::white_balance {
inline std::string sidecarPath(const std::string& source) { return source + ".jcut-white-balance.json"; }
inline nlohmann::json sourceIdentity(const std::string& source) {
    namespace fs=std::filesystem;
    return {{"path",fs::weakly_canonical(source).string()}, {"bytes",fs::file_size(source)},
        {"modified",fs::last_write_time(source).time_since_epoch().count()}};
}
inline bool saveSidecar(const std::string& source, const nlohmann::json& identity,
                        const WhiteBalanceStabilization& effect, const std::string& backend, std::string* error) {
    std::string temporary;
    try {
        if(sourceIdentity(source)!=identity) throw std::runtime_error("Source video changed during analysis");
        nlohmann::json samples=nlohmann::json::array();
        for(const auto& s:effect.samples) samples.push_back({{"sourceFrame",s.sourceFrame},{"logRed",s.logRed},
            {"logBlue",s.logBlue},{"confidence",s.confidence},{"sceneStart",s.sceneStart}});
        nlohmann::json data={{"schema","jcut-white-balance"},{"version",2},{"source",identity},
            {"ignoreHdr10Plus",effect.analyzedIgnoreHdr10Plus},{"referenceSourceFrame",effect.referenceSourceFrame},
            {"backend",backend},{"samples",samples}};
        std::string pattern=sidecarPath(source)+".tmp-XXXXXX";
        std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);
        int fd=mkstemp(name.data());if(fd<0)throw std::runtime_error("Cannot create sidecar beside source video");
        temporary=name.data();const auto bytes=data.dump(2)+"\n";std::size_t offset=0;
        while(offset<bytes.size()) { auto n=write(fd,bytes.data()+offset,bytes.size()-offset);if(n<=0){close(fd);throw std::runtime_error("Sidecar write failed");}offset+=n; }
        int synced=fsync(fd);int closed=close(fd);if(synced || closed)throw std::runtime_error("Sidecar flush failed");
        std::filesystem::rename(temporary,sidecarPath(source));return true;
    } catch(const std::exception& e) { if(!temporary.empty()){std::error_code ec;std::filesystem::remove(temporary,ec);}if(error)*error=e.what();return false; }
}
inline bool loadSidecar(const std::string& source, bool ignoreHdr, std::int64_t first, std::int64_t last,
                        WhiteBalanceStabilization* effect, std::string* error) {
    try {
        if(std::filesystem::file_size(sidecarPath(source))>16*1024*1024)throw std::runtime_error("Sidecar too large");
        std::ifstream in(sidecarPath(source));auto j=nlohmann::json::parse(in);
        if(j.at("schema")!="jcut-white-balance" || j.at("version")!=2 || j.at("source")!=sourceIdentity(source) ||
           j.at("ignoreHdr10Plus")!=ignoreHdr)throw std::runtime_error("Sidecar is stale or uses different color settings");
        WhiteBalanceStabilization e=*effect;e.analyzedSourcePath=source;e.analyzedIgnoreHdr10Plus=ignoreHdr;
        e.referenceSourceFrame=j.at("referenceSourceFrame");e.samples.clear();
        for(const auto& s:j.at("samples"))e.samples.push_back({s.at("sourceFrame"),s.at("logRed"),s.at("logBlue"),s.at("confidence"),s.at("sceneStart")});
        auto clean=sanitizeWhiteBalance(e);
        if(clean.samples.size()!=e.samples.size() || clean.samples.size()<2 || clean.samples.front().sourceFrame>first || clean.samples.back().sourceFrame<last)
            throw std::runtime_error("Sidecar does not cover this clip");
        for(std::size_t i=0;i<e.samples.size();++i)if(!std::isfinite(e.samples[i].logRed)||!std::isfinite(e.samples[i].logBlue)||!std::isfinite(e.samples[i].confidence)||
            (i && e.samples[i].sourceFrame<=e.samples[i-1].sourceFrame))throw std::runtime_error("Invalid sidecar samples");
        *effect=std::move(clean);return true;
    } catch(const std::exception& e){if(error)*error=e.what();return false;}
}
}
