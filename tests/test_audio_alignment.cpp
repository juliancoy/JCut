#include "../audio_alignment_core.h"
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>
using namespace jcut::alignment;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){try{
    Options o;o.featureRate=10;o.windowSeconds=20;o.stepSeconds=30;o.searchSeconds=10;
    std::mt19937 gen(42);std::normal_distribution<double> noise;
    std::vector<double> ref(12000),cand(12600);double low=0;
    for(auto& x:ref){low=.95*low+noise(gen);x=low;}
    constexpr double offset=23,slope=1.0004;
    for(size_t i=0;i<cand.size();++i){double p=(i/o.featureRate-offset)/slope*o.featureRate;int j=std::floor(p);cand[i]=(j>=0&&j+1<int(ref.size()))?ref[j]*(1-(p-j))+ref[j+1]*(p-j):noise(gen);}
    auto m=align(ref,cand,o);
    require(std::abs(m.offset-offset)<.12,"Offset/sign incorrect");
    require(std::abs(m.slope-slope)<.0002,"Clock drift incorrect");
    std::vector<double> interrupted(cand.begin(),cand.begin()+8000);
    for(int i=0;i<1500;++i)interrupted.push_back(noise(gen));
    interrupted.insert(interrupted.end(),cand.begin()+8000,cand.end());
    auto split=align(ref,interrupted,o);
    std::cerr<<"split segments="<<split.segments.size()<<"\n"; for(auto s:split.segments)std::cerr<<s.referenceStart<<" "<<s.referenceEnd<<" "<<s.offset<<"\n";
    require(split.segments.size()>=2,"Recording pause was not modeled as separate segments");
    std::vector<Anchor> a;for(int i=0;i<30;++i)a.push_back({i*120.0,10+i*120*1.0001+.04*std::sin(i*.2),.8,false});
    a[10].candidate+=12;a[20].candidate-=100;
    auto robust=fitModel(a);require(!robust.anchors[10].accepted&&!robust.anchors[20].accepted,"Outliers accepted");
    require(robust.knots.size()>2,"Piecewise drift knots missing");
    bool refused=false;try{normalizedOnsets(std::vector<double>(1000,0));}catch(const std::runtime_error&){refused=true;}require(refused,"Silence accepted");
    refused=false;for(auto& x:cand)x=noise(gen);o.minimumCorrelation=.8;try{align(ref,cand,o);}catch(const std::runtime_error&){refused=true;}require(refused,"Unrelated audio accepted");
    std::cout<<"PASS: offset direction, clock drift, robust outliers, knots, silence, unrelated audio\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
