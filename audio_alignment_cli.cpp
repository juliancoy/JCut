#include "audio_alignment_cli.h"
#include "audio_alignment_core.h"
#include <QCoreApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSaveFile>
#include <QtEndian>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace {
struct Features { std::vector<double> values; double duration; };
Features decode(const QString& path) {
    if(!QFileInfo(path).isFile())throw std::runtime_error("Audio input is not a regular file");
    QProcess proc;proc.setProgram(QStringLiteral("ffmpeg"));
    proc.setArguments({"-nostdin","-v","error","-i",path,"-vn","-ac","1","-ar","16000","-f","s16le","pipe:1"});
    proc.start();if(!proc.waitForStarted())throw std::runtime_error("Cannot start ffmpeg");
    constexpr int hop=533,frame=1066;
    std::vector<double> window(frame),rms,samples;
    for(int i=0;i<frame;++i)window[i]=.5-.5*std::cos(2*std::acos(-1.0)*i/(frame-1));
    QByteArray pending; qint64 count=0;
    while(proc.state()!=QProcess::NotRunning||proc.bytesAvailable()) {
        if(!proc.bytesAvailable()&&!proc.waitForReadyRead(120000)&&proc.state()!=QProcess::NotRunning){proc.kill();proc.waitForFinished();throw std::runtime_error("Audio decoder stalled for 120 seconds");}
        pending+=proc.readAllStandardOutput();const qsizetype bytes=pending.size()&~qsizetype(1);
        for(qsizetype i=0;i<bytes;i+=2){samples.push_back(qFromLittleEndian<qint16>(pending.constData()+i)/32768.0);++count;}
        pending.remove(0,bytes);size_t consumed=0;
        while(consumed+frame<=samples.size()) {
            double sum=0;for(int j=0;j<frame;++j){double x=samples[consumed+j]*window[j];sum+=x*x;}
            rms.push_back(std::sqrt(sum/frame+1e-12));consumed+=hop;
        }
        samples.erase(samples.begin(),samples.begin()+consumed);
    }
    proc.waitForFinished();
    if(proc.exitStatus()!=QProcess::NormalExit||proc.exitCode()!=0||!pending.isEmpty())
        throw std::runtime_error(("ffmpeg decode failed: "+proc.readAllStandardError()).toStdString());
    return {jcut::alignment::normalizedOnsets(rms),count/16000.0};
}
}
int runAudioAlignmentCli(int argc,char** argv) {
    QCoreApplication app(argc,argv);QCommandLineParser p;
    p.setApplicationDescription("Audio-only alignment with robust clock drift and piecewise timing knots. Reference time maps to candidate time.");
    p.addHelpOption();p.addOption({"align-audio","Run headless audio alignment."});
    p.addOption({"reference","Reference audio/media path.","path"});
    p.addOption({"candidate","Candidate audio/media path.","path"});
    p.addOption({"output","New JSON timing model path.","path"});
    p.process(app);
    try {
        for(const auto& name:{"reference","candidate","output"})if(p.value(name).isEmpty())throw std::runtime_error("--reference, --candidate and --output are required");
        if(QFileInfo::exists(p.value("output")))throw std::runtime_error("Refusing to overwrite existing output");
        std::fprintf(stderr,"[align] Decoding reference audio\n");auto reference=decode(p.value("reference"));
        std::fprintf(stderr,"[align] Decoding candidate audio\n");auto candidate=decode(p.value("candidate"));
        std::fprintf(stderr,"[align] Correlating local windows and fitting drift\n");
        auto model=jcut::alignment::align(reference.values,candidate.values);
        QJsonArray anchors,knots,segments;int accepted=0;
        double first=reference.duration,last=0;
        for(auto a:model.anchors){anchors.append(QJsonObject{{"reference_seconds",a.reference},{"candidate_seconds",a.candidate},{"correlation",a.correlation},{"accepted",a.accepted}});if(a.accepted){++accepted;first=std::min(first,a.reference);last=std::max(last,a.reference);}}
        for(auto k:model.knots)knots.append(QJsonObject{{"reference_seconds",k.reference},{"candidate_seconds",k.candidate}});
        for(const auto& segment:model.segments) {
            QJsonArray points;for(auto k:segment.knots)points.append(QJsonObject{{"reference_seconds",k.reference},{"candidate_seconds",k.candidate}});
            segments.append(QJsonObject{{"slope",segment.slope},{"offset_seconds",segment.offset},{"affine_rms_error_seconds",segment.rmsError},
                {"reliable_reference_start_seconds",segment.referenceStart},{"reliable_reference_end_seconds",segment.referenceEnd},{"knots",points}});
        }
        QJsonObject result{{"schema","jcut.audio-alignment.v1"},{"created_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"reference",QFileInfo(p.value("reference")).absoluteFilePath()},{"candidate",QFileInfo(p.value("candidate")).absoluteFilePath()},
            {"reference_duration_seconds",reference.duration},{"candidate_duration_seconds",candidate.duration},
            {"feature_rate_hz",16000.0/533.0},{"model","robust_affine_with_piecewise_residual_knots"},
            {"mapping_direction","candidate_seconds = f(reference_seconds)"},
            {"slope",model.slope},{"offset_seconds",model.offset},{"clock_drift_ppm",(model.slope-1)*1e6},
            {"affine_rms_error_seconds",model.rmsError},{"accepted_anchors",accepted},{"anchors",anchors},{"knots",knots},{"segments",segments},
            {"reliable_reference_start_seconds",first},{"reliable_reference_end_seconds",last},
            {"extrapolation","Not validated outside reliable anchor coverage; gaps over 480 seconds require review"},
            {"discontinuities","Discontinuous runs are separate segments; gaps must not be interpolated"}};
        QSaveFile out(p.value("output"));if(!out.open(QIODevice::WriteOnly))throw std::runtime_error("Cannot open output model");
        const QByteArray json=QJsonDocument(result).toJson();if(out.write(json)!=json.size()||!out.commit())throw std::runtime_error("Cannot save timing model");
        std::fprintf(stderr,"[align] PASS anchors=%d drift_ppm=%.3f rms_seconds=%.4f\n",accepted,(model.slope-1)*1e6,model.rmsError);return 0;
    }catch(const std::exception& e){std::fprintf(stderr,"[align] ERROR: %s\n",e.what());return 2;}
}
