#include "audio_alignment_core.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>
#include <stdexcept>

namespace jcut::alignment {
namespace {
using Complex = std::complex<double>;
double median(std::vector<double> values) {
    if (values.empty()) throw std::runtime_error("No reliable alignment measurements");
    const auto middle = values.begin() + values.size()/2;
    std::nth_element(values.begin(), middle, values.end());
    const double upper = *middle;
    return values.size()%2 ? upper : (upper + *std::max_element(values.begin(),middle))/2;
}
void fft(std::vector<Complex>& a, bool inverse) {
    const size_t n=a.size();
    for (size_t i=1,j=0;i<n;++i) {
        size_t bit=n>>1; for (;j&bit;bit>>=1) j^=bit; j^=bit;
        if (i<j) std::swap(a[i],a[j]);
    }
    const double pi=std::acos(-1.0);
    for (size_t len=2;len<=n;len<<=1) {
        const Complex step=std::polar(1.0,(inverse?2:-2)*pi/len);
        for (size_t i=0;i<n;i+=len) {
            Complex w=1;
            for (size_t j=0;j<len/2;++j,w*=step) {
                const Complex u=a[i+j],v=a[i+j+len/2]*w;
                a[i+j]=u+v; a[i+j+len/2]=u-v;
            }
        }
    }
    if (inverse) for (auto& x:a) x/=double(n);
}
std::vector<double> correlation(const std::vector<double>& a,const std::vector<double>& b) {
    size_t n=1;while(n<a.size()+b.size()-1)n<<=1;
    std::vector<Complex> x(n),y(n);
    std::copy(a.begin(),a.end(),x.begin());
    std::reverse_copy(b.begin(),b.end(),y.begin());
    fft(x,false);fft(y,false);
    for(size_t i=0;i<n;++i)x[i]*=y[i];fft(x,true);
    std::vector<double> out(a.size()+b.size()-1);
    for(size_t i=0;i<out.size();++i)out[i]=x[i].real();return out;
}
}
std::vector<double> normalizedOnsets(const std::vector<double>& rms) {
    if(rms.size()<10)throw std::runtime_error("Audio is too short for alignment");
    std::vector<double> a(rms.size());
    for(size_t i=1;i<a.size();++i)a[i]=std::max(0.0,rms[i]-rms[i-1]);
    double mean=std::accumulate(a.begin(),a.end(),0.0)/a.size(), variance=0;
    for(double x:a)variance+=(x-mean)*(x-mean);
    const double sd=std::sqrt(variance/a.size());
    if(sd<1e-10)throw std::runtime_error("Audio has no measurable activity");
    for(auto& x:a)x=(x-mean)/sd;
    std::vector<double> smooth(a.size());
    for(size_t i=0;i<a.size();++i)for(int k=-2;k<=2;++k) {
        const auto j=static_cast<long long>(i)+k;
        if(j>=0 && j<static_cast<long long>(a.size()))smooth[i]+=a[j]/5;
    }
    return smooth;
}
Model fitModel(std::vector<Anchor> anchors,const Options& options) {
    std::vector<Anchor> reliable;
    for(auto a:anchors)if(std::isfinite(a.reference)&&std::isfinite(a.candidate)&&
        std::isfinite(a.correlation)&&a.correlation>=options.minimumCorrelation)reliable.push_back(a);
    if(reliable.size()<5)throw std::runtime_error("Fewer than five confident alignment anchors");
    std::vector<double> slopes;
    for(size_t i=0;i<reliable.size();++i)for(size_t j=i+1;j<reliable.size();++j) {
        const double dx=reliable[j].reference-reliable[i].reference;
        if(dx>=std::min(600.0,options.stepSeconds*2)) {
            const double s=(reliable[j].candidate-reliable[i].candidate)/dx;
            if(s>.98 && s<1.02)slopes.push_back(s);
        }
    }
    Model model;model.slope=median(slopes);
    std::vector<double> offsets;
    for(auto a:reliable)offsets.push_back(a.candidate-model.slope*a.reference);
    model.offset=median(offsets);
    std::vector<double> residuals;
    for(auto a:reliable)residuals.push_back(std::abs(a.candidate-model.slope*a.reference-model.offset));
    const double tolerance=std::min(2.0,std::max(options.maximumResidualSeconds,4*median(residuals)));
    double xx=0,xy=0,mx=0,my=0;size_t count=0;
    for(auto& a:anchors) {
        a.accepted=a.correlation>=options.minimumCorrelation &&
            std::abs(a.candidate-model.slope*a.reference-model.offset)<=tolerance;
        if(a.accepted){mx+=a.reference;my+=a.candidate;++count;}
    }
    if(count<5 || count<reliable.size()/2)throw std::runtime_error("No dominant consistent timing model");
    mx/=count;my/=count;
    for(auto a:anchors)if(a.accepted){xx+=(a.reference-mx)*(a.reference-mx);xy+=(a.reference-mx)*(a.candidate-my);}
    if(xx<=0)throw std::runtime_error("Alignment anchors have insufficient temporal span");
    model.slope=xy/xx;model.offset=my-model.slope*mx;
    if(model.slope<=.98||model.slope>=1.02)throw std::runtime_error("Implausible clock drift");
    // Median residual knots capture smooth non-affine drift without chasing frame noise.
    std::vector<Anchor> accepted;
    for(auto a:anchors)if(a.accepted)accepted.push_back(a);
    std::sort(accepted.begin(),accepted.end(),[](auto a,auto b){return a.reference<b.reference;});
    for(size_t i=0;i<accepted.size();i+=3) {
        const size_t stop=std::min(i+3,accepted.size());std::vector<double> times,errors;
        for(size_t j=i;j<stop;++j){auto a=accepted[j];times.push_back(a.reference);errors.push_back(a.candidate-model.slope*a.reference-model.offset);}
        const double t=median(times),e=median(errors);model.knots.push_back({t,model.slope*t+model.offset+e});
    }
    for(size_t i=1;i<model.knots.size();++i) {
        const auto a=model.knots[i-1],b=model.knots[i];
        const double slope=(b.candidate-a.candidate)/(b.reference-a.reference);
        if(slope<=.98||slope>=1.02)throw std::runtime_error("Non-monotonic or discontinuous timing knots");
    }
    double error=0;for(auto a:accepted){double r=a.candidate-model.slope*a.reference-model.offset;error+=r*r;}
    model.rmsError=std::sqrt(error/count);model.anchors=std::move(anchors);return model;
}
Model align(const std::vector<double>& reference,const std::vector<double>& candidate,const Options& options) {
    if(!std::isfinite(options.featureRate)||options.featureRate<=0||options.windowSeconds<=0||options.stepSeconds<=0||options.searchSeconds<0||options.minimumCorrelation<=0||options.minimumCorrelation>1)
        throw std::runtime_error("Invalid alignment options");
    const double fps=options.featureRate;
    if(reference.size()<options.windowSeconds*fps*3||candidate.size()<options.windowSeconds*fps*3)
        throw std::runtime_error("Need at least three analysis windows in both recordings");
    std::vector<double> r,v;for(size_t i=0;i<reference.size();i+=15)r.push_back(reference[i]);
    for(size_t i=0;i<candidate.size();i+=15)v.push_back(candidate[i]);
    auto corr=correlation(v,r);double best=-1e300;long long lag=0;
    for(size_t i=0;i<corr.size();++i) {
        const long long l=static_cast<long long>(i)-static_cast<long long>(r.size())+1;
        if(l>=-double(r.size())*.25&&l<=double(v.size())-double(r.size())*.75&&corr[i]>best){best=corr[i];lag=l*15;}
    }
    const int half=std::lround(options.windowSeconds*fps/2),step=std::max(1L,std::lround(options.stepSeconds*fps));
    const long long search=std::lround(options.searchSeconds*fps);
    std::vector<Anchor> anchors;
    for(long long center=half;center+half<static_cast<long long>(reference.size());center+=step) {
        const auto lo=std::max(0LL,center+lag-half-search),hi=std::min(static_cast<long long>(candidate.size()),center+lag+half+search);
        const int n=2*half;if(hi-lo<n)continue;
        std::vector<double> a(reference.begin()+center-half,reference.begin()+center+half),b(candidate.begin()+lo,candidate.begin()+hi);
        const double mean=std::accumulate(a.begin(),a.end(),0.0)/n;double power=0;
        for(auto& x:a){x-=mean;power+=x*x;}if(power<1e-12)continue;
        auto cross=correlation(b,a);double sum=0,square=0;
        for(int j=0;j<n;++j){sum+=b[j];square+=b[j]*b[j];}
        double peak=-1;size_t index=0;
        for(size_t j=0;j+n<=b.size();++j) {
            if(j){sum+=b[j+n-1]-b[j-1];square+=b[j+n-1]*b[j+n-1]-b[j-1]*b[j-1];}
            const double energy=std::max(0.0,square-sum*sum/n);
            const double score=energy>1e-15?cross[j+n-1]/std::sqrt(energy*power):0;
            if(score>peak){peak=score;index=j;}
        }
        anchors.push_back({center/fps,(lo+index+half)/fps,std::clamp(peak,0.0,1.0),false});
    }
    // First find the dominant relationship, then globally reacquire rejected windows.
    // A recording pause is a discontinuity, never a many-minute time stretch.
    const Model initial=fitModel(anchors,options);
    for(size_t k=0;k<anchors.size();++k) {
        if(initial.anchors[k].accepted)continue;
        const long long center=std::llround(anchors[k].reference*fps);
        const int n=2*half;
        std::vector<double> a(reference.begin()+center-half,reference.begin()+center+half);
        const double mean=std::accumulate(a.begin(),a.end(),0.0)/n;double power=0;
        for(auto& x:a){x-=mean;power+=x*x;}
        if(power<1e-12)continue;
        auto cross=correlation(candidate,a);double sum=0,square=0;
        for(int j=0;j<n;++j){sum+=candidate[j];square+=candidate[j]*candidate[j];}
        double peak=-1;size_t index=0;
        for(size_t j=0;j+n<=candidate.size();++j) {
            if(j){sum+=candidate[j+n-1]-candidate[j-1];square+=candidate[j+n-1]*candidate[j+n-1]-candidate[j-1]*candidate[j-1];}
            const double energy=std::max(0.0,square-sum*sum/n);
            const double score=energy>1e-15?cross[j+n-1]/std::sqrt(energy*power):0;
            if(score>peak){peak=score;index=j;}
        }
        anchors[k].candidate=(index+half)/fps;anchors[k].correlation=std::clamp(peak,0.0,1.0);
    }
    std::vector<std::vector<Anchor>> groups;
    for(auto a:anchors) {
        if(a.correlation<options.minimumCorrelation)continue;
        if(groups.empty() || std::abs((a.candidate-a.reference)-(groups.back().back().candidate-groups.back().back().reference))>2.0)
            groups.emplace_back();
        groups.back().push_back(a);
    }
    std::vector<std::vector<Anchor>> runs;
    for(auto& g:groups) {
        auto match=std::find_if(runs.rbegin(),runs.rend(),[&](const auto& run){
            return g.front().reference-run.back().reference<=std::max(options.stepSeconds*3,options.windowSeconds*2) &&
                std::abs((g.front().candidate-g.front().reference)-(run.back().candidate-run.back().reference))<2;
        });
        if(match!=runs.rend())match->insert(match->end(),g.begin(),g.end());
        else runs.push_back(g);
    }
    Model result=initial;result.anchors=anchors;
    for(auto& a:result.anchors)a.accepted=false;
    std::sort(runs.begin(),runs.end(),[](const auto& a,const auto& b){return a.size()>b.size();});
    for(auto& run:runs) {
        if(run.size()<5)continue;
        auto m=fitModel(run,options);
        const auto first=std::find_if(m.anchors.begin(),m.anchors.end(),[](auto a){return a.accepted;});
        const auto last=std::find_if(m.anchors.rbegin(),m.anchors.rend(),[](auto a){return a.accepted;});
        if(first==m.anchors.end())continue;
        const bool conflicts=std::any_of(result.segments.begin(),result.segments.end(),[&](const auto& other){
            if(first->reference<=other.referenceEnd && last->reference>=other.referenceStart)return true;
            const double start=m.slope*first->reference+m.offset,end=m.slope*last->reference+m.offset;
            return last->reference<other.referenceStart ? end>=other.slope*other.referenceStart+other.offset :
                start<=other.slope*other.referenceEnd+other.offset;
        });
        if(conflicts)continue;
        result.segments.push_back({m.slope,m.offset,m.rmsError,first->reference,last->reference,m.knots});
        for(auto& a:result.anchors)if(a.reference>=first->reference&&a.reference<=last->reference && a.correlation>=options.minimumCorrelation &&
            std::abs(a.candidate-m.slope*a.reference-m.offset)<=std::max(.3,options.maximumResidualSeconds))a.accepted=true;
    }
    if(result.segments.empty())throw std::runtime_error("No continuous run of five matching windows");
    std::sort(result.segments.begin(),result.segments.end(),[](auto a,auto b){return a.referenceStart<b.referenceStart;});
    for(size_t i=1;i<result.segments.size();++i) {
        auto a=result.segments[i-1],b=result.segments[i];
        if(b.slope*b.referenceStart+b.offset<=a.slope*a.referenceEnd+a.offset)
            throw std::runtime_error("Matched segments reorder candidate content; manual review required");
    }
    return result;
}
}
