#include "dataset/image_sequence_exporter.hpp"
#include "dataset/raw8_dataset.hpp"
#include "dataset/common_exporter.hpp"
#include "common/ui_text.hpp"
#include "raw_dataset_fixture.hpp"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <iostream>
using namespace prism_viewer::dataset;
namespace fs=std::filesystem;
void check(bool ok,const std::string& text){if(!ok)throw std::runtime_error(text);}
QByteArray readFile(const fs::path& p){QFile f(prism_viewer::common::fromFilesystemPath(p));check(f.open(QIODevice::ReadOnly),"read");return f.readAll();}
QByteArray jpeg(){QImage im(1280,1024,QImage::Format_RGB32);im.fill(QColor(40,90,120));QByteArray b;QBuffer f(&b);f.open(QIODevice::WriteOnly);check(im.save(&f,"JPEG"),"jpeg fixture");return b;}
// Both single-component JPEG and MPP's neutral-chroma JPEG are valid Mono inputs.
std::array<QByteArray,4> monoFixture(const fs::path& dir) {
  fs::create_directory(dir);
  raw_fixture::save(dir/"dataset.info",
      "format=prism-dataset-v6\ndevice_model=413GSV0-Mono\ndevice_serial=mono-fixture\ncomplete=1\n");
  std::array<QByteArray,4> originals;
  for (unsigned c=0;c<4;++c) {
    QImage image(1280,1024,QImage::Format_Grayscale8);
    for (int y=0;y<image.height();++y) {
      auto* row=image.scanLine(y);
      for (int x=0;x<image.width();++x) row[x]=uint8_t(x+y+31*c);
    }
    if (c%2) image=image.convertToFormat(QImage::Format_RGB32);
    QBuffer file(&originals[c]);
    check(file.open(QIODevice::WriteOnly) && image.save(&file,"JPEG"),"Mono JPEG fixture");
    const auto prefix="cam"+std::to_string(c);
    raw_fixture::save(dir/(prefix+".bin"),originals[c].toStdString());
    raw_fixture::save(dir/(prefix+".tum"),"1.000000 "+prefix+".bin 0 "+std::to_string(originals[c].size())+" 1500\n");
  }
  return originals;
}
void checkMono(const fs::path& root,const std::array<QByteArray,4>& originals) {
  auto data=inspectImageSequence(root/"mono");
  check(!data.profile && data.metadata.at("device_model")=="413GSV0-Mono","Mono record path");
  for (const auto* suffix:{"mono-png","mono-images"}) {
    const auto receipt=QJsonDocument::fromJson(readFile(root/suffix/"export.json")).object();
    check(receipt["device_model"]=="413GSV0-Mono" && receipt["device_serial"]=="mono-fixture" &&
          !receipt.contains("raw_pixels"),"Mono identity lost");
  }
  for (unsigned c=0;c<4;++c) {
    check(data.cameras[c].size()==1 && !data.cameras[c][0].raw8,"unexpected Mono image entry");
    const auto decoded=loadDatasetImage(data.cameras[c][0]);
    check(decoded.size()==QSize(1280,1024) && decoded.allGray(),"Mono dataset playback");
    const auto camera="camera"+std::to_string(c);
    const auto png=root/"mono-png"/camera;
    const auto bytes=readFile(png/"00000000_1000000.png");
    check(bytes.size()>25 && bytes[24]==8 && bytes[25]==0,"PNG must be single-channel 8-bit");
    check(QImage::fromData(bytes,"PNG").convertToFormat(QImage::Format_RGB32)==decoded.convertToFormat(QImage::Format_RGB32),
          "Mono PNG pixels changed");
    check(readFile(png/"frames.csv").contains("1280,1024,Gray8,,"),"invalid Mono CSV metadata");
    check(readFile(root/"mono-images"/camera/"00000000_1000000.jpg")==originals[c],"Mono JPEG changed");
  }
}
std::vector<uint8_t> mixedFrame(unsigned c){
  constexpr uint32_t id=7;constexpr uint64_t time=1234567;
  if(c==1||c==2){
    std::vector<uint8_t> pixels(4096*3072);
    for(size_t i=0;i<pixels.size();++i)pixels[i]=uint8_t(32+(i/256)%192);
    auto b=native8_fixture::header(c,id,time,prism::capture::rawCrc32(pixels.data(),pixels.size()));
    native8_fixture::put(b,8,4096);native8_fixture::put(b,16,uint32_t(pixels.size()));
    native8_fixture::put(b,64,uint32_t(pixels.size()/256));native8_fixture::put(b,68,3);native8_fixture::put(b,72,6000);
    b[38]=4;native8_fixture::put(b,52,id);
    for(size_t i=0;i<pixels.size();i+=256)b.insert(b.end(),{0,pixels[i],pixels[i]});
    native8_fixture::seal(b);return b;
  }
  const auto original=jpeg();std::vector<uint8_t> h(64);
  std::memcpy(h.data(),"PRJ1",4);h[4]=2;h[5]=64;h[28]=uint8_t(c);h[29]=1;h[30]=4;
  native8_fixture::put(h,8,1280);native8_fixture::put(h,12,1024);native8_fixture::put(h,16,id);
  native8_fixture::put(h,20,1200);native8_fixture::put(h,24,2048);native8_fixture::put(h,32,uint32_t(time));
  native8_fixture::put(h,40,prism::capture::rawCrc32(reinterpret_cast<const uint8_t*>(original.data()),original.size()));
  native8_fixture::put(h,44,uint32_t(original.size()));native8_fixture::put(h,48,id);
  native8_fixture::put(h,60,prism::capture::rawCrc32(h.data(),60));
  std::vector<uint8_t> b={255,216,255,239,0,66};b.insert(b.end(),h.begin(),h.end());b.insert(b.end(),original.begin()+2,original.end());return b;
}
void mixed(const fs::path& p){
  fs::create_directory(p);std::string info="format=prism-mixed-dataset-v1\ndevice_model=21312V0\ndevice_serial=test-serial\ncodec=per-camera-jpeg-and-raw8-rice\ncamera_count=4\ncomplete=1\n";
  for(unsigned c=0;c<4;++c){
    auto b=mixedFrame(c);const auto prefix="camera"+std::to_string(c);const bool raw=c==1||c==2;
    raw_fixture::save(p/(prefix+(raw?".pr8-stream":".mjpg-stream")),std::string(b.begin(),b.end()));
    QJsonObject row{{"offset",0},{"bytes",int(b.size())},{"frame_id",7},{"timestamp_us",1234567},{"timing_mode",4},{"trigger_sequence",7},
      {"raw_crc32",double(prism::capture::rawLe32(b.data()+(raw?20:46)))},{"encoded_crc32",double(raw?prism::capture::rawLe32(b.data()+48):prism::capture::rawCrc32(b.data(),b.size()))},{"dropped_before",0}};
    raw_fixture::save(p/(prefix+".jsonl"),QJsonDocument(row).toJson(QJsonDocument::Compact).toStdString()+"\n");
    info+=prefix+"_images=1\n";
  }
  raw_fixture::save(p/"dataset.info",info);
}
int main(int argc,char** argv){
  QCoreApplication app(argc,argv);
  try{
    if(argc==3&&std::string(argv[1])=="--ui") {
      QTemporaryDir temp;check(temp.isValid(),"UI temp");
      auto r=prism_viewer::common::toFilesystemPath(temp.path());mixed(r/"mixed");
      raw_fixture::create(r/"raw415",true,true,4);
      raw_fixture::create(r/"b8g2",true,true,4,false,1,1,{true});
      fs::create_directory(r/"partial413");
      auto j=jpeg();raw_fixture::save(r/"partial413/frames.bin",j.toStdString());
      raw_fixture::save(r/"partial413/dataset.info","format=prism-dataset-v6\ndevice_model=413GSV0\ncomplete=1\n");
      raw_fixture::save(r/"partial413/cam0.tum","0.000000 frames.bin 0 "+std::to_string(j.size())+" 1000\n");
      const auto exportFromUi=[&](const char* name,bool png) {
        QStringList args{"--image-export-self-test",prism_viewer::common::fromFilesystemPath(r/name),temp.path()};
        if(png)args<<"--png";
        QProcess process;process.start(QString::fromLocal8Bit(argv[2]),args);
        check(process.waitForFinished(60000),"UI export timeout");
        std::cout<<name<<": "<<process.readAllStandardOutput().toStdString()<<process.readAllStandardError().toStdString();
        check(process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,"UI export failed");
      };
      const auto mono=monoFixture(r/"mono");
      for(const auto* name:{"mixed","raw415","b8g2","partial413","mono"})exportFromUi(name,false);
      for(const auto* name:{"raw415","b8g2","partial413","mono"})exportFromUi(name,true);
      checkMono(r,mono);
      check(readFile(r/"partial413-images/camera0/00000000_0.jpg")==j,"partial413 UI JPEG mismatch");
      check(QImage::fromData(readFile(r/"partial413-png/camera0/00000000_0.png"),"PNG").convertToFormat(QImage::Format_RGB888)
            ==QImage::fromData(j,"JPG").convertToFormat(QImage::Format_RGB888),
            "413 UI PNG mismatch");
      for(const auto* name:{"raw415","b8g2"}) {
        const auto file="camera0/00000000_2000000.png";
        check(readFile(r/(std::string(name)+"-png")/file)==readFile(r/(std::string(name)+"-images")/file),
              "415 PNG action changed Bayer data");
      }
      check(fs::exists(r/"mixed-images/camera1/frames.csv"),"UI did not export camera index");return 0;
    }
    if(argc==3){
      const auto input=prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[1]));
      const auto output=prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[2]));
      auto result=exportImageSequence(input,output);check(result.success,result.error);
      auto index=inspectImageSequence(input);
      for(unsigned c=0;c<4;++c){unsigned ordinal=0;for(auto& e:index.cameras[c]){
        std::ostringstream filename;filename<<std::setw(8)<<std::setfill('0')<<ordinal++<<'_'<<e.timestamp_us<<(e.raw8?".png":".jpg");
        QFile f(e.absolute_path);check(f.open(QIODevice::ReadOnly)&&f.seek(e.byte_offset),"source read");auto bytes=f.read(e.byte_size);
        auto out=output/("camera"+std::to_string(c))/filename.str();
        if(e.raw8){
          const auto raw=prism::capture::decodeRawImage(std::vector<uint8_t>(bytes.begin(),bytes.end()));
          QImage png(prism_viewer::common::fromFilesystemPath(out));check(png.size()==QSize(raw.width,raw.height),"real PNG geometry");
          for(unsigned y=0;y<raw.height;++y)for(unsigned x=0;x<raw.width;++x)
            check(qGray(png.pixel(x,y))==prism::capture::rawPixel(raw,size_t(y)*raw.width+x),"real PNG pixel mismatch");
        }else check(readFile(out)==bytes,"real JPEG byte mismatch");
      }}
      for(auto n:result.images)std::cout<<n<<' ';std::cout<<"PASS real JPEG bytes and all PNG pixels\n";return 0;
    }
    QTemporaryDir tmp;check(tmp.isValid(),"temp");auto root=prism_viewer::common::toFilesystemPath(tmp.path());
    const auto mono=monoFixture(root/"mono");
    auto monoJpeg=exportImageSequence(root/"mono",root/"mono-images");
    auto monoPng=exportImageSequence(root/"mono",root/"mono-png",{},{},ImageSequenceFormat::Png);
    check(monoJpeg.success && monoPng.success,monoJpeg.error+monoPng.error);
    checkMono(root,mono);
    const auto commonMono=exportCommonDataset(root/"mono",root/"mono-common");
    check(commonMono.success && commonMono.images==monoJpeg.images,commonMono.error);
    check(QJsonDocument::fromJson(readFile(root/"mono-common/export.json")).object()["device_model"]=="413GSV0-Mono",
          "Mono common export mislabeled");
    auto legacy=root/"413";fs::create_directory(legacy);auto jpg=jpeg();
    raw_fixture::save(legacy/"dataset.info","format=prism-dataset-v6\ndevice_model=413GSV0\ncomplete=1\ntime_domain=unknown\n");
    for(unsigned c=0;c<4;++c){raw_fixture::save(legacy/("cam"+std::to_string(c)+".tum"),"0.000000 frames.bin 0 "+std::to_string(jpg.size())+" 1000\n");}
    raw_fixture::save(legacy/"frames.bin",jpg.toStdString());
    auto a=exportImageSequence(legacy,root/"413-images");check(a.success,a.error);check(a.images==std::array<uint64_t,4>{1,1,1,1},"413 counts");
    check(readFile(root/"413-images/camera0/00000000_0.jpg")==jpg,"JPEG bytes changed");
    check(readFile(root/"413-images/camera0/frames.csv").contains(",0,1000,,,,,,"),"unknown metadata fabricated");
    const auto png413=exportImageSequence(legacy,root/"413-png",{},{},ImageSequenceFormat::Png);
    check(png413.success&&png413.images==a.images,"413 PNG counts");
    const auto decoded=QImage::fromData(jpg,"JPG").convertToFormat(QImage::Format_RGB888);
    for(unsigned c=0;c<4;++c) {
      const auto out=root/"413-png"/("camera"+std::to_string(c));
      const auto image=QImage::fromData(readFile(out/"00000000_0.png"),"PNG");
      check(!image.isNull()&&image.convertToFormat(QImage::Format_RGB888)==decoded,"JPEG to PNG changed colors");
      check(!fs::exists(out/"00000000_0.jpg"),"unexpected JPEG in PNG sequence");
      const auto csv=readFile(out/"frames.csv");
      check(csv.contains("\"00000000_0.png\",0,1000,,,,,,1280,1024,RGB8,,\"frames.bin\",0,"),"PNG index lost metadata");
    }
    check(readFile(legacy/"frames.bin")==jpg,"source changed during PNG conversion");
    const auto receipt=QJsonDocument::fromJson(readFile(root/"413-png/export.json")).object();
    check(receipt["image_format"]=="PNG"&&receipt.contains("jpeg_pixels")&&!receipt.contains("raw_pixels"),"413 PNG receipt");
    check(nextImageSequencePath(prism_viewer::common::fromFilesystemPath(legacy),tmp.path(),ImageSequenceFormat::Png)
          ==tmp.filePath("413-png-2"),"repeat PNG export path");
    auto common413=exportCommonDataset(legacy,root/"413-common");check(common413.success,common413.error);
    check(readFile(root/"413-common/cameras/camera0/00000000_0.jpg")==jpg,"common 413 JPEG changed");
    check(!exportImageSequence(legacy,root/"413-images").success,"overwrite permitted");check(!exportImageSequence(legacy,legacy/"out").success,"source nested export permitted");
    unsigned done=0;auto cancelled=exportImageSequence(legacy,root/"cancelled",[&](uint64_t n,const std::string&){done=unsigned(n);},[&]{return done==1;});
    check(cancelled.cancelled&&!fs::exists(root/"cancelled"),"cancel published partial output");
    done=0;
    auto pngCancelled=exportImageSequence(legacy,root/"cancelled-png",[&](uint64_t n,const std::string&){done=unsigned(n);},
        [&]{return done==1;},ImageSequenceFormat::Png);
    check(pngCancelled.cancelled&&!fs::exists(root/"cancelled-png")&&readFile(legacy/"frames.bin")==jpg,
          "cancelled PNG export changed source or published partial output");
    for(auto& e:fs::directory_iterator(root))check(e.path().filename().string().find(".prism-image-export-")!=0,"staging leaked");
    raw_fixture::save(legacy/"cam0.tum","1.000000 ../escape.jpg 0 100 1000\n");raw_fixture::save(root/"escape.jpg",jpg.toStdString());
    check(!exportImageSequence(legacy,root/"escaped").success,"path escape accepted");
    raw_fixture::save(legacy/"cam0.tum","1.000000 frames.bin 999999 100 1000\n");check(!exportImageSequence(legacy,root/"truncated").success,"invalid offset accepted");
    auto raw=root/"415";raw_fixture::create(raw,true,true,4);
    auto b=exportImageSequence(raw,root/"415-images");check(b.success,b.error);check(b.images==std::array<uint64_t,4>{2,0,2,3},"415 drop/absent counts");
    QImage rawPng(prism_viewer::common::fromFilesystemPath(root/"415-images/camera0/00000000_2000000.png"));check(!rawPng.isNull()&&rawPng.size()==QSize(5120,3072),"415 PNG size");
    for(int y=0;y<rawPng.height();++y)for(int x=0;x<rawPng.width();++x)check(qGray(rawPng.pixel(x,y))==0x83,"415 pixel changed");
    auto common415=exportCommonDataset(raw,root/"415-common");check(common415.success,common415.error);
    check(common415.images==b.images&&readFile(root/"415-common/cameras/camera0/00000000_2000000.png")==readFile(root/"415-images/camera0/00000000_2000000.png"),"common 415 PNG/count changed");
    auto current=root/"415-b8g2";
    auto manifest=raw_fixture::create(current,true,true,4,false,1,1,{true});
    const auto extracted=exportImageSequence(current,root/"415-b8g2-images");
    check(extracted.success&&extracted.images==b.images,"B8G2 image export");
    QImage currentPng(prism_viewer::common::fromFilesystemPath(root/"415-b8g2-images/camera0/00000000_2000000.png"));
    check(currentPng==rawPng,"B8G2 PNG pixels changed");
    manifest.replace(manifest.find("b8g2"),4,"rice");raw_fixture::save(current/"dataset.info",manifest);
    check(!exportImageSequence(current,root/"bad-codec").success&&
          !validateRaw8Dataset(current,{},{}).valid,"B8G2 bytes in a Rice manifest accepted");
    mixed(root/"21312");auto c=exportImageSequence(root/"21312",root/"21312-images");check(c.success,c.error);
    check(readFile(root/"21312-images/camera0/00000000_1234567.jpg")==readFile(root/"21312/camera0.mjpg-stream"),"21312 JPEG changed");
    QImage png(prism_viewer::common::fromFilesystemPath(root/"21312-images/camera1/00000000_1234567.png"));
    check(png.size()==QSize(4096,3072),"21312 PNG size");
    for(int y=0;y<png.height();++y)for(int x=0;x<png.width();++x)check(qGray(png.pixel(x,y))==32+((size_t(y)*4096+x)/256)%192,"21312 Bayer pixel changed");
    check(readFile(root/"21312-images/export.json").contains("test-serial"),"serial omitted");
    check(readFile(root/"21312-images/camera1/frames.csv").contains(",1234567,1000,2048,7,7,4,0,4096,3072,Bayer8,"),"RAW metadata lost");
    auto commonMixed=exportCommonDataset(root/"21312",root/"21312-common");check(commonMixed.success,commonMixed.error);
    for(unsigned camera=0;camera<4;++camera){const auto file="camera"+std::to_string(camera)+"/00000000_1234567"+(camera==1||camera==2?".png":".jpg");
      check(readFile(root/"21312-common/cameras"/file)==readFile(root/"21312-images"/file),"common mixed image changed");}
    auto info=readFile(root/"21312/dataset.info");info.replace("complete=1","complete=0");raw_fixture::save(root/"21312/dataset.info",info.toStdString());
    check(!exportImageSequence(root/"21312",root/"incomplete").success,"active recording accepted");
    info.replace("complete=0","complete=1");raw_fixture::save(root/"21312/dataset.info",info.toStdString());
    {std::fstream f(root/"21312/camera1.pr8-stream",std::ios::in|std::ios::out|std::ios::binary);f.seekp(81);f.put(0);}
    check(!exportImageSequence(root/"21312",root/"corrupt").success&&!fs::exists(root/"corrupt"),"corrupt RAW published");
    std::cout<<"PASS 413GSV0-Mono Gray8/JPEG and four-camera playback; 413/JPEG exact + PNG colors;415/21312 PNG all pixels;metadata;cancel;bounds;corruption;source protection\n";
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
