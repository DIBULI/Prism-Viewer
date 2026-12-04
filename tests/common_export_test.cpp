#include "dataset/common_exporter.hpp"
#include "common/ui_text.hpp"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <cstring>
#include <fstream>
#include <iostream>

using namespace prism_viewer::dataset;
namespace fs=std::filesystem;
void check(bool ok,const std::string& text){if(!ok)throw std::runtime_error(text);}
void save(const fs::path& p,const std::string& s){std::ofstream f(p,std::ios::binary);f<<s;check(bool(f),"fixture write");}
QByteArray read(const fs::path& p){QFile f(prism_viewer::common::fromFilesystemPath(p));check(f.open(QIODevice::ReadOnly),"read "+p.u8string());return f.readAll();}
void put(std::string& s,uint64_t n,unsigned bytes){for(unsigned i=0;i<bytes;++i)s+=char(n>>(i*8));}
std::string point(int32_t x,int32_t y,int32_t z,bool xt=false,int32_t offset=0){
  std::string s;put(s,uint32_t(x),4);put(s,uint32_t(y),4);put(s,uint32_t(z),4);put(s,77,1);put(s,4,1);
  if(xt){put(s,19,2);put(s,uint32_t(offset),4);put(s,2,1);put(s,201,1);put(s,0,2);}
  else{put(s,3,1);put(s,1,1);}return s;
}
uint64_t le(const QByteArray& b,int pos,int n){check(pos>=0&&pos+n<=b.size(),"binary range");uint64_t r=0;for(int i=0;i<n;++i)r|=uint64_t(uint8_t(b[pos+i]))<<(8*i);return r;}
float f32(const QByteArray& b,int p){auto bits=uint32_t(le(b,p,4));float f;std::memcpy(&f,&bits,4);return f;}
double f64(const QByteArray& b,int p){auto bits=le(b,p,8);double f;std::memcpy(&f,&bits,8);return f;}
QByteArray pcd(const fs::path& p,unsigned count){
  auto bytes=read(p);check(bytes.contains("POINTS "+QByteArray::number(count)+"\n"),"PCD count");
  const auto at=bytes.indexOf("DATA binary\n");check(at>0,"PCD header");auto payload=bytes.mid(at+12);
  check(payload.size()==int(count)*48,"PCD record size");return payload;
}
void fixture(const fs::path& p){
  fs::create_directory(p);
  save(p/"dataset.info","format=prism-dataset-v6\ndevice_model=413GSV0\ndevice_serial=00-test-serial\ncomplete=1\ntime_domain=unsynchronized\n");
  save(p/"imu0.tum","# SI units\n0.000000 1 -2 9.81 0.1 -0.2 0.3\n1.000001 4 5 6 7 8 9\n1.000001 10 11 12 13 14 15\n0.999999 16 17 18 19 20 21\n");
  save(p/"imu1.tum","");
  save(p/"lidar_imu.tum","1.000001 1 2 3 4 5 6 4 28 1 4294967295 1790000000000000001 1 0\n1.000002 7 8 9 10 11 12\n");
  const std::string a=point(1001,-2002,3003),b=point(-4004,5005,-6006);
  const auto xt=point(1,2,3,true,-100)+point(4,5,6,true,200);
  save(p/"points.bin",a+b+a+b+xt+a);
  save(p/"lidar.tum","1.000000 points.bin 0 32 2 4 28 1 10 1790000000000000001 100 1 0\n"
      "1.050000 points.bin 32 16 1 4 28 1 11 1790000000000000002 0 1 0\n"
      "1.100000 points.bin 48 16 1 4 28 1 12 1790000000000000003 50 1 0\n"
      "2.000000 points.bin 64 48 2 3 1 1 13 0 0 1 0\n"
      "3.000000 points.bin 112 16 1 1 28 1 14 0\n");
  const std::string sentence="$GPRMC,000001.00,V,\"original\"*00\r\n";
  save(p/"gnss_observations.bin",sentence);
  save(p/"gnss_observations.csv","recording_elapsed_us,agent_session,sequence,agent_received_monotonic_ms,byte_offset,byte_size,checksum_valid\n10,2,7,800,0,"+std::to_string(sentence.size())+",0\n");
  save(p/"gnss_receiver.csv","recording_elapsed_us,receiver_epoch,receiver_time_scale,latitude_deg\n10,2400:200000,GPS,22.123456789\n");
  save(p/"time_sync.csv","elapsed_us,state\n0,unsynchronized\n");
  save(p/"imu_metadata.csv","sensor_id,sample_id,timestamp_synced,sample_gap\n0,27,0,0\n");
  save(p/"cors_rtcm.bin",std::string("\xd3\x00\x01\x00",4));save(p/"cors_rtcm.csv","offset,bytes\n0,4\n");
}
void noStages(const fs::path& root){for(const auto& f:fs::directory_iterator(root))check(f.path().filename().u8string().find(".prism-")!=0,"partial export directory leaked");}
int main(int argc,char** argv){
  QCoreApplication app(argc,argv);
  try {
    if(argc==3&&std::string(argv[1])!="--ui"){
      auto r=exportCommonDataset(prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[1])),prism_viewer::common::toFilesystemPath(QString::fromLocal8Bit(argv[2])));
      check(r.success,r.error);std::cout<<"PASS export; images=";for(auto n:r.images)std::cout<<n<<',';
      std::cout<<" imu="<<r.imu_samples[0]<<','<<r.imu_samples[1]<<" lidar_points="<<r.lidar_points<<" lidar_imu="<<r.lidar_imu_samples<<" gnss="<<r.gnss_observations<<'\n';return 0;
    }
    QTemporaryDir tmp;check(tmp.isValid(),"temp");auto root=prism_viewer::common::toFilesystemPath(tmp.path());
    if(argc==3&&std::string(argv[1])=="--ui"){
      const auto source=root/fs::u8path("仅 IMU 数据");fs::create_directory(source);
      save(source/"dataset.info","format=prism-dataset-v6\ndevice_model=413GSV0\ncomplete=1\n");
      std::ofstream rows(source/"imu0.tum");for(unsigned n=0;n<100000;++n)rows<<n<<".000001 1 2 3 4 5 6\n";rows.close();
      for(bool cancel:{true,false}){
        QProcess process;QStringList args={"--common-export-self-test",prism_viewer::common::fromFilesystemPath(source),tmp.path()};if(cancel)args<<"--cancel";
        process.start(QString::fromLocal8Bit(argv[2]),args);check(process.waitForFinished(60000),"UI timeout");
        std::cout<<process.readAllStandardOutput().toStdString()<<process.readAllStandardError().toStdString();
        check(process.exitStatus()==QProcess::NormalExit&&process.exitCode()==0,"common export UI failed");noStages(root);
      }
      check(read(root/fs::u8path("仅 IMU 数据-common/imu/imu0.csv")).count('\n')==100001,"UI sample loss");return 0;
    }
    auto source=root/fs::u8path("数据集 with spaces");fixture(source);const auto output=root/fs::u8path("通用 export");
    const auto original=read(source/"imu0.tum");auto result=exportCommonDataset(source,output);check(result.success,result.error);
    check(result.imu_samples==std::array<uint64_t,2>{4,0}&&result.lidar_imu_samples==2&&result.lidar_points==7&&result.lidar_files==4&&result.lidar_batches==5&&result.gnss_observations==1,"export counts");
    const auto csv=read(output/"imu/imu0.csv");check(csv.contains("0,1,-2,9.81,0.1,-0.2,0.3\n")&&csv.contains("1000001,10,11,12,13,14,15\n999999,16,17,18,19,20,21\n"),"IMU values/order changed");
    const auto l=read(output/"lidar/imu.csv");check(l.contains("1790000000000000001,1,0\n")&&l.contains("1000002,7,8,9,10,11,12,,,,,,,\n"),"LiDAR IMU timing fabricated/lost");
    auto data=pcd(output/"lidar/00000000_1000000.pcd",3);
    check(f32(data,0)==float(1001)/1000.f&&int32_t(le(data,20,4))==-2002&&f32(data,12)==77,"point coordinates/reflectivity");
    check(f64(data,28)==0&&le(data,36,1)==1&&f64(data,48+28)==10000&&le(data,96+36,1)==0,"Livox point times");
    check(le(data,37,1)==4&&le(data,42,1)==3&&le(data,43,1)==1&&le(data,44,4)==10&&le(data,96+44,4)==11,"point attributes/batch membership");
    auto xt=pcd(output/"lidar/00000002_2000000.pcd",2);
    check(f64(xt,28)==-100&&f64(xt,48+28)==200&&le(xt,38,2)==19&&le(xt,40,1)==2&&le(xt,41,1)==201,"XT32 offsets/attributes");
    auto legacy=pcd(output/"lidar/00000003_3000000.pcd",1);check(le(legacy,36,1)==0,"unknown point time fabricated");
    check(read(output/"lidar/batches.csv").contains("1790000000000000001"),"integer timestamp lost precision");
    check(read(output/"gnss/gnss_receiver.csv")==read(source/"gnss_receiver.csv")&&read(output/"gnss/raw/cors_rtcm.bin")==read(source/"cors_rtcm.bin"),"GNSS source changed");
    check(read(output/"gnss/sentences.csv").contains("10,2,7,800,0,\"$GPRMC,000001.00,V,\"\"original\"\"*00\r\n\"\n"),"GNSS sentence lost/invalid filtered");
    auto receipt=QJsonDocument::fromJson(read(output/"export.json")).object();
    check(receipt["device_serial"].toString()=="00-test-serial"&&receipt["nonincreasing_sensor_timestamps"].toInt()==2&&receipt["zero_sensor_timestamps"].toInt()==1,"receipt provenance");
    check(read(source/"imu0.tum")==original,"source overwritten");
    check(read(source/"imu_metadata.csv")==read(output/"metadata/imu_metadata.csv"),"IMU synchronization/sample metadata lost");
    check(!exportCommonDataset(source,output).success&&!exportCommonDataset(source,source/"export").success,"source/existing output overwritten");
    bool stop=false;auto cancelled=exportCommonDataset(source,root/"cancel",[&](uint64_t,const std::string& stream){if(stream=="LiDAR")stop=true;},[&]{return stop;});
    check(cancelled.cancelled&&!fs::exists(root/"cancel"),"cancel published partial output");noStages(root);
    bool changed=false;auto mutation=exportCommonDataset(source,root/"mutated",[&](uint64_t,const std::string& stream){if(stream=="imu0.tum"&&!changed){changed=true;save(source/"imu0.tum",original.toStdString()+"2.0 1 2 3 4 5 6\n");}});
    check(!mutation.success&&mutation.error.find("Source changed")!=std::string::npos&&!fs::exists(root/"mutated"),"concurrent source mutation accepted");save(source/"imu0.tum",original.toStdString());
    save(source/"lidar.tum","1.0 points.bin 9999 16 1 4 28 1 0 0\n");check(!exportCommonDataset(source,root/"bad-range").success,"invalid LiDAR offset accepted");
    save(source/"lidar.tum","1.0 ../outside.bin 0 16 1 4 28 1 0 0\n");check(!exportCommonDataset(source,root/"escape").success,"path escape accepted");
#ifndef _WIN32
    fs::remove(source/"lidar.tum");fs::create_symlink(output/"imu/imu0.csv",source/"lidar.tum");check(!exportCommonDataset(source,root/"symlink").success,"linked source accepted");fs::remove(source/"lidar.tum");
#endif
    save(source/"lidar.tum","");save(source/"imu0.tum","1.0 nan 1 2 3 4 5\n");check(!exportCommonDataset(source,root/"nan").success,"nonfinite IMU accepted");
    unsigned invalid=0;
    for(const auto* stamp:{"-1.0","1abc.0","18446744073709551615.0","1.000000001"}){
      save(source/"imu0.tum",std::string(stamp)+" 1 2 3 4 5 6\n");
      check(!exportCommonDataset(source,root/("bad-time-"+std::to_string(invalid++))).success,"invalid/overflowing timestamp accepted");
    }
    save(source/"imu0.tum",original.toStdString());save(source/"dataset.info","device_model=413GSV0\ncomplete=0\n");check(!exportCommonDataset(source,root/"active").success,"active recording accepted");noStages(root);
    std::cout<<"PASS common export: SI CSV, exact timestamps/order, binary PCD, GNSS, Unicode paths, cancellation, source protection\n";
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
