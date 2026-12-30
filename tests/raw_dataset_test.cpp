#include "gnss_playback_fixture.hpp"
#include "dataset/raw8_dataset.hpp"
#include "common/ui_text.hpp"
#include "ui/bayer_preview.hpp"
#include "raw_dataset_fixture.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QProcess>
#include <iostream>
using namespace prism_viewer::dataset;
void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
int main(int argc,char** argv){
  QCoreApplication app(argc,argv);
  try{
    if(argc==3&&std::string(argv[1])=="--gnss-ui") {
      QTemporaryDir data;check(data.isValid(),"temp GNSS");
      const auto root=prism_viewer::common::toFilesystemPath(data.path());
      raw_fixture::create(root);
      gnss_fixture::create(root);
      QProcess process;process.start(QString::fromLocal8Bit(argv[2]),{"--gnss-playback-self-test",data.path()});
      check(process.waitForFinished(45000),"GNSS UI timeout");
      std::cout<<process.readAllStandardOutput().toStdString()<<process.readAllStandardError().toStdString();
      check(process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,"profile GNSS UI failed");return 0;
    }
    if(argc==3 && std::string(argv[1])=="--capture-ui") {
      for(bool b8g2:{false,true}) {
        QTemporaryDir fixture;check(fixture.isValid(),"capture fixture directory");
        // One PRG8 trigger exercises playback with no later events.
        raw_fixture::create(prism_viewer::common::toFilesystemPath(fixture.path()),false,false,4,false,1,1,
                            {b8g2,b8g2?2u:1u});
        for(const auto& flag:{"--raw8-live-metadata-self-test","--raw8-recording-self-test","--dataset-playback-self-test"}) {
          QProcess process;
          QStringList args{QString::fromLatin1(flag),fixture.path()};
          if(args.front()=="--raw8-recording-self-test")args<<"2";
          process.start(QString::fromLocal8Bit(argv[2]),args);
          check(process.waitForFinished(60000),"415 UI timed out");
          std::cout<<process.readAllStandardOutput().toStdString()<<process.readAllStandardError().toStdString();
          check(process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,flag);
        }
      }
      return 0;
    }
    if(argc==3 && std::string(argv[1])=="--ui") {
      QTemporaryDir fixture; check(fixture.isValid(),"UI fixture temp directory");
      const auto root=prism_viewer::common::toFilesystemPath(fixture.path());
      raw_fixture::create(root,true,true);
      QProcess process; process.start(QString::fromLocal8Bit(argv[2]), {"--dataset-playback-self-test",fixture.path()});
      check(process.waitForFinished(60000),"UI test timed out");
      std::cout<<process.readAllStandardOutput().toStdString()<<process.readAllStandardError().toStdString();
      check(process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,"UI replay test failed");return 0;
    }
    if(argc==3 && std::string(argv[1])=="--create") {
      const auto root=prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[2]));
      check(!std::filesystem::exists(root),"fixture target must not exist");
      raw_fixture::create(root,true,true);return 0;
    }
    if(argc==2){
      const auto root=prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[1]));
      const auto validation=validateRaw8Dataset(root,{},{});
      for(const auto& i:validation.issues)std::cout<<i.file<<": "<<i.message<<'\n';
      check(validation.valid,"real dataset validation failed");
      const auto data=loadRaw8Dataset(root);
      for(size_t c=0;c<4;++c){std::cout<<"camera"<<c<<"="<<data.cameras[c].size()<<'\n';
        if(!data.cameras[c].empty())check(!loadProfileDatasetImage(data.cameras[c].back()).isNull(),"real tail decode");}
      std::cout<<"PASS real frames="<<validation.checked_records<<" steps="<<data.timestamps.size()<<'\n';return 0;
    }
    QTemporaryDir dir;check(dir.isValid(),"temp dir");
    const auto root=prism_viewer::common::toFilesystemPath(dir.path());
    auto info=raw_fixture::create(root);
    auto data=loadRaw8Dataset(root);
    check(data.cameras[3].size()==3 && data.timestamps.size()==9,"unequal counts lost");
    check(data.display.front()[0]==0 && data.display.front()[1]==-1,"future sample shown");
    check(data.display.back()[3]==2,"tail frame omitted");
    auto image=loadRaw8DatasetImage(data.cameras[0][0]);
    check(image.size()==QSize(5120,3072)&&image.constScanLine(0)[0]==0x83,"grayscale mapping");
    check(prism_viewer::ui::isNativeBayerPreview(image),"replay missing Bayer preview provenance");
    const auto display=prism_viewer::ui::raw8ThumbnailSource(image);
    check(display.size()==QSize(2560,1536)&&prism_viewer::ui::isRaw8Preview(display)&&
          !prism_viewer::ui::isNativeBayerPreview(display),"replay thumbnail filtering");
    check(image.constScanLine(0)[0]==0x83&&image.size()==QSize(5120,3072),"replay native image mutated");
    auto v=validateRaw8Dataset(root,{},{});check(v.valid&&v.checked_records==9,"full validation");
    check(validateRaw8Dataset(root,{},[]{return true;}).cancelled,"cancel");
    // Text manifests only for new writers; early on-device JSON still replays.
    QJsonObject legacy{{"schema",1},{"model","Prism-415RSV0"},{"codec","raw8-rice-lossless"},
        {"complete",true},{"width",5120},{"height",3072},{"source_bits",8},{"camera_count",4},
        {"fps_per_camera",1},{"bytes",double(data.bytes)},{"frames",QJsonArray{2,2,2,3}}};
    raw_fixture::save(root/"dataset.info",QJsonDocument(legacy).toJson().toStdString());
    check(loadRaw8Dataset(root).timestamps==data.timestamps,"legacy JSON");
    auto rejects=[&]{try{(void)loadRaw8Dataset(root);}catch(const std::exception&){return true;}return false;};
    raw_fixture::save(root/"dataset.info",info+"complete=0\n");check(rejects(),"duplicate metadata");
    auto incomplete=info;incomplete.replace(incomplete.find("complete=1"),10,"complete=0");
    raw_fixture::save(root/"dataset.info",incomplete);check(rejects(),"incomplete accepted");
    raw_fixture::save(root/"dataset.info",info);
    {std::fstream f(root/"camera0.pr8-stream",std::ios::binary|std::ios::in|std::ios::out);f.seekp(81);f.put(1);}
    check(!validateRaw8Dataset(root,{},{}).valid,"encoded corruption accepted");
    bool crc=false;try{loadRaw8DatasetImage(data.cameras[0][0]);}catch(const std::exception&){crc=true;}check(crc,"display CRC");
    raw_fixture::create(root);
    // Match a deliberately wrong decoded CRC in the header and JSON index.
    // Structural checks must pass, but full pixel verification must reject it.
    {
      QFile index(QString::fromStdString((root/"camera0.jsonl").string()));
      check(index.open(QIODevice::ReadOnly),"index read");auto lines=index.readAll().split('\n');index.close();
      auto row=QJsonDocument::fromJson(lines[0]).object();const uint32_t wrong=uint32_t(row["raw_crc32"].toDouble())^1;
      row["raw_crc32"]=double(wrong);lines[0]=QJsonDocument(row).toJson(QJsonDocument::Compact);
      raw_fixture::save(root/"camera0.jsonl",lines.join('\n').toStdString());
      std::fstream f(root/"camera0.pr8-stream",std::ios::binary|std::ios::in|std::ios::out);
      std::vector<uint8_t> h(80);f.read(reinterpret_cast<char*>(h.data()),80);
      native8_fixture::put(h,20,wrong);native8_fixture::sealHeader(h);
      f.seekp(0);f.write(reinterpret_cast<const char*>(h.data()),80);
    }
    check(loadRaw8Dataset(root).cameras[0].size()==2,"decoded CRC fixture structure");
    check(!validateRaw8Dataset(root,{},{}).valid,"decoded pixel corruption accepted");
    info=raw_fixture::create(root,true,true);data=loadRaw8Dataset(root);
    check(data.dropped[0]==3&&data.dropped[1]==2&&data.cameras[1].empty(),"drop accounting");
    check(data.display.back()[2]==-1,"stale stream retained");
    v=validateRaw8Dataset(root,{},{});check(v.valid&&v.checked_records==7&&v.total_warnings==3,"drop validation");
    auto bad=info;const auto pos=bad.find("camera0_dropped_tail=1");bad.replace(pos,22,"camera0_dropped_tail=2");
    raw_fixture::save(root/"dataset.info",bad);check(rejects(),"tail drop mismatch accepted");
    raw_fixture::save(root/"dataset.info",info);
    raw_fixture::save(root/"camera2.jsonl","{\"offset\":-1}\n");check(rejects(),"negative/missing index accepted");
    raw_fixture::create(root);
    {std::ofstream f(root/"camera3.pr8-stream",std::ios::app|std::ios::binary);f.put(0);}
    check(rejects(),"trailing data accepted");
    raw_fixture::create(root,false,false,4);data=loadRaw8Dataset(root);
    check(!data.ordinal_only&&data.timestamps.size()==3,"common trigger timeline not grouped by actual time");
    check(data.display[0]==std::array<int,4>{0,0,0,0},"equal trigger instants mismatch");
    v=validateRaw8Dataset(root,{},{});check(v.valid&&v.checked_records==9&&
        v.time_domain=="common-external-trigger-device-clock","common metadata/CRC validation");
    raw_fixture::create(root,false,false,4,true);data=loadRaw8Dataset(root);
    check(data.ordinal_only&&data.display.size()==3&&data.cameras[2].size()==2&&
          data.cameras[2][0].timestamp_us==0,"unknown timing lost original image");
    for(unsigned c=0;c<4;++c)for(unsigned i=0;i<data.cameras[c].size();++i)
      check(data.display[i][c]==int(i),"ordinal browse omitted source frame");
    v=validateRaw8Dataset(root,{},{});check(v.valid&&v.checked_records==9&&
        v.time_domain=="unknown-or-mixed-image-clocks","unknown preserved without fabricated sync");
    for(unsigned source_step:{1u,3u})for(unsigned stride:{2u,4u})for(bool drops:{false,true}){
      info=raw_fixture::create(root,drops,drops,4,false,stride,source_step);data=loadRaw8Dataset(root);
      check(data.cameras[3].size()==3&&data.cameras[3][1].frame_id-data.cameras[3][0].frame_id==source_step*stride,
            "sampled source frame IDs lost");
      check(data.cameras[3][1].timestamp_us-data.cameras[3][0].timestamp_us==500000ULL*stride,
            "sampled source time changed");
      check(data.dropped[0]==(drops?3u:0u),"intentional sampling reported as loss");
      v=validateRaw8Dataset(root,{},{});check(v.valid,"sampled replay validation failed");
      auto malformed=info;auto p=malformed.find("camera0_sampled_out=");
      malformed.replace(p,malformed.find('\n',p)-p,"camera0_sampled_out=999");
      raw_fixture::save(root/"dataset.info",malformed);check(rejects(),"bad sampling count accepted");
      malformed=info;p=malformed.find("source_milli_fps=2000");
      malformed.replace(p,21,"source_milli_fps=1000");
      raw_fixture::save(root/"dataset.info",malformed);check(rejects(),"unqualified source cadence accepted");
    }
    std::cout<<"PASS RAW8 text/legacy, common-trigger and unknown timing, counts/timeline, grayscale, full CRC, drops, sampling, cancellation, corruption/bounds\n";
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
