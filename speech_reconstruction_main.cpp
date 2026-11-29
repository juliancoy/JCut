// Native speech restoration: 4096-bin complex Loiacono gain models and a
// separate waveform residual model for echo/bandwidth reconstruction.
// Both execute on Vulkan without an FFT/STFT processing path.
#include <net.h>
#include <gpu.h>
#include <layer.h>
#include <command.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr int Frame=2048, Bins=4096, Synth=128, Hop=64;
constexpr double Pi=3.14159265358979323846;
std::vector<float> readRaw(const std::string& path)
{
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    if(!f) throw std::runtime_error("cannot open input");
    const auto size=f.tellg();
    if(size<=0||size%4||size>std::streamoff(48000LL*3600*4))
        throw std::runtime_error("input must be nonempty mono float32 PCM, at most one hour");
    std::vector<float> x(size_t(size)/4);
    f.seekg(0);f.read(reinterpret_cast<char*>(x.data()),size);
    if(!f||!std::all_of(x.begin(),x.end(),[](float v){return std::isfinite(v);}))
        throw std::runtime_error("invalid or nonfinite PCM input");
    return x;
}
class VulkanLifetime {
public:
    explicit VulkanLifetime(bool active):active_(active) {if(active_) ncnn::create_gpu_instance();}
    ~VulkanLifetime() {if(active_) ncnn::destroy_gpu_instance();}
private:
    bool active_;
};
ncnn::Mat run(ncnn::Net& net,const ncnn::Mat& input,const char* from,const char* to,bool cpu)
{
    auto ex=net.create_extractor();
    ncnn::Mat result;
    if(cpu) {
        if(ex.input(from,input)||ex.extract(to,result)) throw std::runtime_error("CPU inference failed");
    } else {
        ncnn::VkCompute cmd(net.vulkan_device());
        ncnn::VkMat gpuIn,gpuOut;
        cmd.record_upload(input,gpuIn,net.opt);
        if(ex.input(from,gpuIn)||ex.extract(to,gpuOut,cmd)) throw std::runtime_error("Vulkan inference failed");
        cmd.record_download(gpuOut,result,net.opt);
        if(cmd.submit_and_wait()) throw std::runtime_error("Vulkan submission failed");
    }
    if(result.empty()||result.elempack!=1) throw std::runtime_error("invalid projection result");
    return result;
}
void load(ncnn::Net& net,const std::string& path,bool cpu)
{
    if(net.load_param((path+".param").c_str())||net.load_model((path+".bin").c_str()))
        throw std::runtime_error("failed to load model: "+path);
    if(!cpu) for(const auto* layer:net.layers())
        if(layer->type!="Input"&&!layer->support_vulkan)
            throw std::runtime_error("model contains a layer without Vulkan support");
}
void restoreWaveform(const std::vector<float>& x,const std::string& model,
                     const std::vector<std::string>& paths,bool cpu,int device,
                     int tile,float strength,int grid,bool identity,bool endpointFade)
{
    constexpr int Align=64,Halo=12288;
    VulkanLifetime vulkan(!cpu);
    std::unique_ptr<ncnn::VkBlobAllocator> blob;
    std::unique_ptr<ncnn::VkStagingAllocator> staging;
    ncnn::Net net;
    net.opt.num_threads=4;net.opt.use_vulkan_compute=!cpu;
    net.opt.use_fp16_packed=false;net.opt.use_fp16_storage=false;
    net.opt.use_fp16_arithmetic=false;net.opt.use_packing_layout=false;
    if(!cpu) {
        if(device<0) device=ncnn::get_default_gpu_index();
        if(device<0||device>=ncnn::get_gpu_count()) throw std::runtime_error("no matching Vulkan device; no automatic CPU fallback");
        net.set_vulkan_device(device);
        blob=std::make_unique<ncnn::VkBlobAllocator>(net.vulkan_device());
        staging=std::make_unique<ncnn::VkStagingAllocator>(net.vulkan_device());
        net.opt.blob_vkallocator=blob.get();net.opt.workspace_vkallocator=blob.get();net.opt.staging_vkallocator=staging.get();
        std::cerr<<"backend=Vulkan device="<<ncnn::get_gpu_info(device).device_name()<<" precision=FP32\n";
    } else std::cerr<<"backend=CPU (explicit reference mode)\n";
    load(net,model,cpu);
    double energy=0;for(float v:x) energy+=double(v)*v;
    const float scale=float(std::max(std::sqrt(energy/x.size()),1e-7));
    std::vector<float> recovered(x.size());
    const size_t chunk=size_t(tile)*Align;
    for(size_t first=0;first<x.size();first+=chunk) {
        const size_t end=std::min(x.size(),first+chunk),lo=first>Halo?first-Halo:0,hi=std::min(x.size(),end+Halo);
        const size_t width=((hi-lo+Align-1)/Align)*Align;
        ncnn::Mat wave(int(width),1,1);wave.fill(0.f);
        float* input=wave.channel(0);
        for(size_t i=lo;i<hi;++i) input[i-lo]=x[i]/scale;
        const ncnn::Mat result=run(net,wave,"wave","restored",cpu);
        if(result.w!=int(width)||result.h!=1||result.c!=1) throw std::runtime_error("invalid waveform reconstruction shape");
        const float* data=result.channel(0);
        for(size_t i=first;i<end;++i) {
            recovered[i]=data[i-lo]*scale;
            if(!std::isfinite(recovered[i])) throw std::runtime_error("nonfinite waveform reconstruction");
        }
    }
    for(size_t k=0;k<paths.size();++k) {
        const float amount=identity?0.f:(grid?float(k)/(grid-1):strength);
        std::vector<float> y(x.size());float peak=0;
        for(size_t i=0;i<x.size();++i) {
            const double distance=double(std::min(i,x.size()-1-i))/Halo;
            const float envelope=endpointFade?float(.5-.5*std::cos(Pi*std::min(distance,1.))):1.f;
            y[i]=x[i]+amount*envelope*(recovered[i]-x[i]);peak=std::max(peak,std::abs(y[i]));
        }
        std::ofstream out(paths[k],std::ios::binary);
        out.write(reinterpret_cast<const char*>(y.data()),std::streamsize(y.size()*4));out.close();
        if(!out) throw std::runtime_error("failed to write waveform reconstruction");
        std::cerr<<"stage=waveform-reconstruction samples="<<y.size()<<" peak="<<peak<<" strength="<<amount<<" fft=none\n";
    }
}
}
int main(int argc,char** argv)
{
    try {
        std::string model,input,output;
        bool cpu=false,identity=false;
        int tile=128,device=-1;
        float strength=1.f;
        int strengthSteps=0;
        for(int i=1;i<argc;++i) {
            const std::string arg=argv[i];
            if(arg=="--cpu") {cpu=true;continue;}
            if(arg=="--identity") {identity=true;continue;}
            if(arg=="--help") {
                std::cout<<"jcut_speech_restore --model PREFIX --input MONO_48K.f32 --output OUT.f32 [--strength 0..1] [--strength-grid N] [--device N] [--tile-frames N] [--cpu] [--identity]\nLoiacono strength scales log-gains; zero still executes analysis/synthesis.\nWaveform strength scales the predicted residual; zero returns the input.\n--strength-grid N renders N equally spaced strengths to OUT.f32.INDEX, sharing prediction.\n";
                return 0;
            }
            if(i+1>=argc) throw std::runtime_error("missing argument value");
            const std::string value=argv[++i];
            if(arg=="--model") model=value;
            else if(arg=="--input") input=value;
            else if(arg=="--output") output=value;
            else if(arg=="--device") device=std::stoi(value);
            else if(arg=="--tile-frames") tile=std::stoi(value);
            else if(arg=="--strength") {
                size_t used=0;strength=std::stof(value,&used);
                if(used!=value.size()) throw std::runtime_error("invalid strength");
            }
            else if(arg=="--strength-grid") {
                size_t used=0;strengthSteps=std::stoi(value,&used);
                if(used!=value.size()||strengthSteps<2||strengthSteps>101) throw std::runtime_error("invalid strength grid");
            }
            else throw std::runtime_error("unknown option: "+arg);
        }
        if(input.empty()||output.empty()||model.empty()||tile<1||tile>2048||!std::isfinite(strength)||strength<0||strength>1)
            throw std::runtime_error("invalid arguments; use --help");
        const int variants=strengthSteps?strengthSteps:1;
        std::vector<std::string> outputPaths;
        for(int k=0;k<variants;++k) {
            outputPaths.push_back(output+(strengthSteps?"."+std::to_string(k):""));
            if(std::filesystem::exists(outputPaths.back())) throw std::runtime_error("refusing to replace existing output");
        }
        identity=identity||(!strengthSteps&&strength==0.f);
        auto x=readRaw(input);
        std::ifstream metadata(model+".meta");
        std::string magic;int rate=0,n=0,bins=0,synth=0,hop=0,halo=0;
        metadata>>magic;
        if(magic=="JCUT_WAVEFORM_V1"||magic=="JCUT_WAVEFORM_V2") {
            int align=0;metadata>>rate>>align>>halo;
            if(!metadata||rate!=48000||align!=64||halo!=12288) throw std::runtime_error("incompatible waveform reconstruction model");
            restoreWaveform(x,model,outputPaths,cpu,device,tile,strength,strengthSteps,identity,magic=="JCUT_WAVEFORM_V2");
            return 0;
        }
        metadata>>rate>>n>>bins>>synth>>hop>>halo;
        const bool normalized=magic=="JCUT_LOIACONO_V3";
        if(!metadata||(!normalized&&magic!="JCUT_LOIACONO_V2")||rate!=48000||n!=Frame||bins!=Bins||synth!=Synth||hop!=Hop||halo!=(normalized?54:16))
            throw std::runtime_error("requires a compatible 4096-bin Loiacono v2/v3 model; FFT v1 checkpoints are incompatible");
        VulkanLifetime vulkan(!cpu);
        std::unique_ptr<ncnn::VkBlobAllocator> blob;
        std::unique_ptr<ncnn::VkStagingAllocator> staging;
        ncnn::Net net,analysis,synthesis;
        net.opt.num_threads=4;
        net.opt.use_vulkan_compute=!cpu;
        net.opt.use_fp16_packed=false;
        net.opt.use_fp16_storage=false;
        net.opt.use_fp16_arithmetic=false;
        net.opt.use_packing_layout=false;
        if(!cpu) {
            if(device<0) device=ncnn::get_default_gpu_index();
            if(device<0||device>=ncnn::get_gpu_count()) throw std::runtime_error("no matching Vulkan device; no automatic CPU fallback");
            net.set_vulkan_device(device);
            analysis.set_vulkan_device(device);
            synthesis.set_vulkan_device(device);
            blob=std::make_unique<ncnn::VkBlobAllocator>(net.vulkan_device());
            staging=std::make_unique<ncnn::VkStagingAllocator>(net.vulkan_device());
            net.opt.blob_vkallocator=blob.get();
            net.opt.workspace_vkallocator=blob.get();
            net.opt.staging_vkallocator=staging.get();
            std::cerr<<"backend=Vulkan device="<<ncnn::get_gpu_info(device).device_name()<<" precision=FP32\n";
        } else std::cerr<<"backend=CPU (explicit reference mode)\n";
        analysis.opt=net.opt;synthesis.opt=net.opt;
        load(analysis,model+".analysis",cpu);
        load(synthesis,model+".synthesis",cpu);
        if(!identity) load(net,model,cpu);
        std::cerr<<"transform=complex-Loiacono bins=4096 range_hz=20:23980 windows=256:2048 hop=64 fft=none\n";
        const int frames=int(x.size()/Hop)+1;
        std::vector<float> window(Synth);
        for(int i=0;i<Synth;++i) window[i]=float(.5-.5*std::cos(2*Pi*i/Synth));
        std::vector<std::vector<double>> sums(variants,std::vector<double>(x.size()+Synth,0));
        std::vector<double> norm(x.size()+Synth,0);
        for(int first=0;first<frames;first+=tile) {
            const int end=std::min(frames,first+tile),lo=std::max(0,first-halo),hi=std::min(frames,end+halo),count=hi-lo;
            ncnn::Mat wave(Frame,count);
            for(int t=lo;t<hi;++t) {
                float* row=wave.row(t-lo);
                for(int j=0;j<Frame;++j) {
                    const auto pos=int64_t(t)*Hop+j-Frame/2;
                    row[j]=pos>=0&&pos<int64_t(x.size())?x[size_t(pos)]:0.f;
                }
            }
            const ncnn::Mat coefficients=run(analysis,wave,"data","coefficients",cpu);
            if(coefficients.w!=2*Bins||coefficients.h!=count) throw std::runtime_error("invalid Loiacono analysis shape");
            ncnn::Mat prediction;
            if(!identity) {
                ncnn::Mat feat(count,Bins,2);
                float* magnitude=feat.channel(0);float* frequency=feat.channel(1);
                for(int t=0;t<count;++t) {
                    const float* row=coefficients.row(t);
                    float scale=0.1f;
                    if(normalized) {
                        double energy=0;
                        for(int f=0;f<Bins;++f)
                            energy+=double(row[f])*row[f]+double(row[Bins+f])*row[Bins+f];
                        scale=float(std::max(std::sqrt(energy/Bins),1e-6));
                    }
                    for(int f=0;f<Bins;++f) {
                        const float mag=std::hypot(row[f],row[Bins+f]);
                        magnitude[size_t(f)*count+t]=std::log1p(normalized?mag/scale:mag*10.f);
                        frequency[size_t(f)*count+t]=float(f)/(Bins-1);
                    }
                }
                prediction=run(net,feat,"features","log_gain",cpu);
                if(prediction.w!=count||prediction.h!=Bins||prediction.c!=1)
                    throw std::runtime_error("invalid neural output shape");
            }
            const float* pred=identity?nullptr:static_cast<const float*>(prediction.data);
            ncnn::Mat logGain(Bins,end-first);
            for(int t=first;t<end;++t) for(int f=0;f<Bins;++f) {
                const auto at=[&](int frame) {
                    const float v=pred[size_t(f)*count+std::clamp(frame,0,frames-1)-lo];
                    if(!std::isfinite(v)) throw std::runtime_error("nonfinite network prediction");
                    return std::clamp(v,-2.3f,1.1f);
                };
                logGain.row(t-first)[f]=pred?(at(t-1)+2*at(t)+at(t+1))*.25f:0.f;
            }
            for(int k=0;k<variants;++k) {
            const float amount=strengthSteps?float(k)/(strengthSteps-1):strength;
            ncnn::Mat corrected(2*Bins,end-first);
            for(int t=first;t<end;++t) {
                const float* source=coefficients.row(t-lo);float* dest=corrected.row(t-first);
                for(int f=0;f<Bins;++f) {
                    const float gain=std::exp(amount*logGain.row(t-first)[f]);
                    dest[f]=source[f]*gain;dest[Bins+f]=source[Bins+f]*gain;
                }
            }
            const auto centers=run(synthesis,corrected,"data","coefficients",cpu);
            if(centers.w!=Synth||centers.h!=end-first) throw std::runtime_error("invalid Loiacono synthesis shape");
            for(int t=first;t<end;++t) {
                const float* row=centers.row(t-first);
                for(int j=0;j<Synth;++j) {
                    const size_t pos=size_t(t)*Hop+j;
                    sums[k][pos]+=double(row[j])*window[j];
                    if(k==0) norm[pos]+=window[j];
                }
            }
            }
        }
        for(int k=0;k<variants;++k) {
        std::vector<float> y(x.size());float peak=0;
        for(size_t i=0;i<y.size();++i) {
            y[i]=float(sums[k][i+Synth/2]/std::max(norm[i+Synth/2],1e-12));
            if(!std::isfinite(y[i])) throw std::runtime_error("nonfinite reconstruction");
            peak=std::max(peak,std::abs(y[i]));
        }
        std::ofstream out(outputPaths[k],std::ios::binary);
        out.write(reinterpret_cast<const char*>(y.data()),std::streamsize(y.size()*4));out.close();
        if(!out) throw std::runtime_error("failed to write output");
        std::cerr<<"samples="<<y.size()<<" peak="<<peak<<" tile_frames="<<tile<<" strength="<<(strengthSteps?float(k)/(strengthSteps-1):strength)<<"\n";
        }
        return 0;
    } catch(const std::exception& e) {
        std::cerr<<"speech reconstruction: "<<e.what()<<"\n";return 1;
    }
}
