// Batch color review using the same source decoder, GPU probes and timeline
// renderer as the ImGui editor. Sidecar writes require the explicit write mode.
#include "editor_document_core_json.h"
#include "standalone_timeline_renderer.h"
#include "standalone_export_renderer.h"
#include "speech_filter_core.h"
#include "gpu_color_processor.h"
#include "white_balance_sidecar.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using nlohmann::json;
namespace fs = std::filesystem;
int main(int argc, char** argv) try {
    jcut::DecoderPolicySettingsCore policy;
    policy.decodePreference=jcut::DecodePreferenceCore::HardwareZeroCopy;
    policy.hardwareDevice=jcut::DecodeHardwareDeviceCore::Cuda;
    if((argc==5 || argc==6) && (std::string(argv[1])=="export" || std::string(argv[1])=="export-gpu" || std::string(argv[1])=="export-cpu")) {
        std::string error;auto document=jcut::loadEditorDocumentCoreFromFile(argv[2],&error);
        if(!document)throw std::runtime_error(error);
        if(fs::exists(document->exportRequest.outputPath))throw std::runtime_error("Output already exists");
        jcut::resolveSpeechFilter(*document,argv[3]);
        json ranges=json::array();
        for(const auto& r:jcut::effectivePlaybackRanges(*document))ranges.push_back({{"startFrame",r.startFrame},{"endFrame",r.endFrame}});
        std::cout<<document->speechFilterStatus<<"; "<<ranges.size()<<" ranges\n"<<std::flush;
        jcut::standalone_render::ExportRenderRequest request;
        request.document=*document;request.rootDirectory=argv[3];request.decoderPolicy=policy;
        request.requireGpu=std::string(argv[1])=="export-gpu";
        request.forceCpu=std::string(argv[1])=="export-cpu";
        if(argc==6) {request.outputFrameLimit=std::stoll(argv[5]);if(request.outputFrameLimit<=0)throw std::runtime_error("Frame limit must be positive");}
        std::int64_t last=-5000;
        auto result=jcut::standalone_render::exportTimelineToFile(request,[&](const auto& p){
            if(p.elapsedMs-last>=5000 || p.framesCompleted==p.totalFrames) {
                std::cout<<p.framesCompleted<<"/"<<p.totalFrames<<" frames; elapsed "<<p.elapsedMs/1000
                         <<"s; remaining "<<p.estimatedRemainingMs/1000<<"s; "<<p.encoderLabel<<"; "<<p.exportPipeline<<'\n'<<std::flush;
                last=p.elapsedMs;
            }
            return true;
        });
        json report={{"success",result.success},{"message",result.message},{"output",document->exportRequest.outputPath},
            {"framesRendered",result.framesRendered},{"elapsedMs",result.elapsedMs},{"encoder",result.encoderLabel},
            {"hardwareEncode",result.usedHardwareEncode},{"usedGpu",result.usedGpu},
            {"effectiveRenderBackend",result.effectiveRenderBackend},{"exportPipeline",result.exportPipeline},
            {"encoderHardwareFrames",result.encoderHardwareFrames},{"cudaExternalTransfer",result.cudaExternalTransfer},
            {"gpuTransferLabel",result.gpuTransferLabel},{"fallbackReason",result.exportPathFallbackReason},
            {"decodeAndOverlayMs",result.renderDecodeStageMs},{"gpuComposeAndTransferMs",result.renderCompositeStageMs},
            {"encodeMs",result.encodeStageMs},{"speechFilterEnabled",document->speechFilterEnabled},
            {"videoTransition",document->speechFilterFrameTransitionMode},
            {"videoFadeFrames",document->speechFilterFrameCrossfadeFrames},
            {"ranges",ranges},{"skippedClips",result.skippedClips},{"skippedClipReasonCounts",result.skippedClipReasonCounts}};
        std::ofstream out(argv[4]);out<<report.dump(2)<<'\n';
        if(!out)throw std::runtime_error("Export report write failed");
        std::cout<<result.message<<'\n';return result.success?0:1;
    }
    if(argc==4 && std::string(argv[1])=="write-sidecar") {
        std::ifstream input(argv[3]);json data;input>>data;
        jcut::WhiteBalanceStabilization effect;effect.enabled=true;
        effect.referenceSourceFrame=data.at("referenceSourceFrame");
        effect.analyzedIgnoreHdr10Plus=data.at("analyzedIgnoreHdr10Plus");
        for(const auto& p:data.at("samples"))effect.samples.push_back({p.at("sourceFrame"),p.at("logRed"),p.at("logBlue"),p.at("confidence"),p.at("sceneStart")});
        auto clean=jcut::sanitizeWhiteBalance(effect);
        if(clean.samples.size()!=effect.samples.size() || clean.samples.size()<2)throw std::runtime_error("Invalid calibration samples");
        std::string error;
        if(!jcut::white_balance::saveSidecar(argv[2],jcut::white_balance::sourceIdentity(argv[2]),clean,
            "CUDA to Vulkan; neutral-region histograms; statistics-only readback",&error))throw std::runtime_error(error);
        return 0;
    }
    if(argc>=6 && std::string(argv[1])=="render") {
        std::string error;auto document=jcut::loadEditorDocumentCoreFromFile(argv[2],&error);
        if(!document)throw std::runtime_error(error);
        fs::create_directories(argv[4]);
        jcut::standalone_render::TimelineRenderer renderer;
        jcut::standalone_render::TimelineRenderRequest req;
        req.document=*document;req.rootDirectory=argv[3];req.outputSize={1920,1080};
        req.decoderPolicy=policy;req.applyMasterOutputSubtitleOffset=true;
        json report=json::array();
        for(int i=5;i<argc;++i) {
            req.timelineFrame=std::stoi(argv[i]);auto result=renderer.renderFrame(req);
            if(!result.success||result.image.empty())throw std::runtime_error(result.message);
            const auto& im=result.image;
            std::ofstream file(fs::path(argv[4])/(std::string(argv[i])+".ppm"),std::ios::binary);
            file<<"P6\n"<<im.size.width<<" "<<im.size.height<<"\n255\n";
            for(int y=0;y<im.size.height;++y)for(int x=0;x<im.size.width;++x)
                file.write(reinterpret_cast<const char*>(im.bytes.data()+y*im.strideBytes+x*4),3);
            if(!file)throw std::runtime_error("Snapshot write failed");
            report.push_back({{"frame",req.timelineFrame},{"gpuWhiteBalance",result.whiteBalanceAppliedOnGpu},{"hardware",result.hardwareAccelerated}});
            std::cout<<argv[i]<<" rendered\n"<<std::flush;
        }
        std::ofstream(fs::path(argv[4])/"render-report.json")<<report.dump(2)<<'\n';return 0;
    }
    if((argc==7 || argc==8) && std::string(argv[1])=="probe") {
        int last=std::stoi(argv[4]),step=std::stoi(argv[5]);bool ignoreHdr=std::stoi(argv[6])!=0;
        if(last<0||step<1)throw std::runtime_error("Invalid frame range");
        json boundsKeys=json::array();
        if(argc==8) {std::ifstream input(argv[7]);input>>boundsKeys;}
        jcut::standalone_render::StandaloneMediaFrameDecoder decoder(argv[2],policy);
        jcut::vulkan::GpuColorProcessor gpu;json probes=json::array();std::string error;
        for(int frame=0;;frame=std::min(last,frame+step)) {
            auto retained=decoder.retainFrame(frame,ignoreHdr);jcut::white_balance::Probe p;p.sourceFrame=frame;
            std::array<float,4> bounds{0,0,1,1};
            for(std::size_t k=0;k<boundsKeys.size();++k) {
                if(boundsKeys[k].at("frame").get<int>()>frame)break;
                bounds=boundsKeys[k].at("bounds").get<std::array<float,4>>();
                if(k+1<boundsKeys.size() && boundsKeys[k+1].value("interpolate",true)) {
                    int a=boundsKeys[k].at("frame"),b=boundsKeys[k+1].at("frame");
                    if(b<=a)throw std::runtime_error("Region keyframes must be ordered");
                    double t=std::clamp(double(frame-a)/(b-a),0.,1.);
                    auto next=boundsKeys[k+1].at("bounds").get<std::array<float,4>>();
                    for(int n=0;n<4;++n)bounds[n]+=t*(next[n]-bounds[n]);
                }
            }
            if(!retained.success||!gpu.probe(*retained.frame,&p,&error,bounds))throw std::runtime_error("GPU probe failed: "+retained.message+error);
            json regions=json::array();
            for(const auto& r:p.regions)regions.push_back({r.valid,r.logRed,r.logBlue,r.shape,r.luma});
            probes.push_back({{"sourceFrame",frame},{"regions",regions}});
            if(probes.size()%100==0)std::cout<<frame<<" / "<<last<<'\n'<<std::flush;
            if(frame==last)break;
        }
        std::ofstream out(argv[3]);out<<json({{"source",argv[2]},{"ignoreHdr10Plus",ignoreHdr},{"backend","CUDA to Vulkan; statistics-only readback"},{"probes",probes}}).dump();
        if(!out)throw std::runtime_error("Probe write failed");return 0;
    }
    std::cerr<<"Usage: jcut_color_review render STATE ROOT OUTDIR FRAME FRAME...\n"
             <<"       jcut_color_review export[-gpu|-cpu] STATE ROOT REPORT_JSON [FRAME_LIMIT]\n"
             <<"       jcut_color_review write-sidecar SOURCE EFFECT_JSON\n"
             <<"       jcut_color_review probe SOURCE OUTJSON LAST_FRAME STEP IGNORE_HDR10PLUS [REGION_KEYS_JSON]\n";return 2;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
