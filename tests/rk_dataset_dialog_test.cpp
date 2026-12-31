#include "ui/rk_dataset_dialog.hpp"
#include "ui/app_theme.hpp"
#include "common/ui_text.hpp"
#include "raw_dataset_fixture.hpp"
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMap>
#include <QtCore/QSettings>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QImage>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialog>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QTableWidget>
#include <iostream>

namespace {
QByteArray readFile(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Cannot read " + path.toStdString());
  return file.readAll();
}
QMap<QString,QByteArray> contents(const QString& path) {
  QMap<QString,QByteArray> files;
  const QDir dir(path);
  for (const auto& name:dir.entryList(QDir::Files)) files.insert(name,readFile(dir.filePath(name)));
  return files;
}
}

int main(int argc,char** argv) {
  QApplication app(argc,argv);prism_viewer::ui::applyLightApplicationTheme(app);
  QTemporaryDir settings;QSettings::setDefaultFormat(QSettings::IniFormat);
  if (!settings.isValid()) return 1;
  QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
  prism_viewer::dataset::RkDatasetAccess access;
  access.list=[] {std::vector<prism::RecordedDataset> rows;
    for(int i=0;i<4;++i)rows.push_back({"capture-test-"+std::to_string(i),123,i!=2,i!=3});return rows;};
  // Row 3 is a complete B8G2 recording with no v6 flag in the SDK listing.
  enum class Scenario { Jpeg, Raw8, NoImages, Cancel, Original };
  for (auto scenario:{Scenario::Jpeg,Scenario::Raw8,Scenario::NoImages,Scenario::Cancel,Scenario::Original}) {
    const bool b8g2=scenario==Scenario::Raw8, missing=scenario==Scenario::NoImages, chinese=b8g2;
    const int row=b8g2?3:missing?1:0;
    const QString saved=settings.filePath(QStringLiteral("saved %1").arg(int(scenario)));
    const QString output=saved+QStringLiteral("-png");
    const auto root=prism_viewer::common::toFilesystemPath(saved);
    if (b8g2) {
      raw_fixture::create(root,false,false,4,false,1,1,{true,1});
    } else {
      std::filesystem::create_directory(root);
      raw_fixture::save(root/"dataset.info","format=prism-dataset-v6\ndevice_model=413GSV0\ncomplete=1\n");
      if (!missing) {
        QImage image(64,32,QImage::Format_RGB32);image.fill(qRgb(34,110,205));
        if (!image.save(saved+"/frame.jpg","JPEG")) return 1;
        raw_fixture::save(root/"cam0.tum","1.000000 frame.jpg 0 "+std::to_string(std::filesystem::file_size(root/"frame.jpg"))+" 1000\n");
      }
    }
    const auto original=contents(saved);
    access.download=[&](const std::string& name,const std::string& parent,
                        const prism::DatasetProgress& progress,const prism::DatasetCancel& cancel) {
      if (name!="capture-test-"+std::to_string(row) || parent!=settings.path().toStdString() || cancel())
        throw std::runtime_error("Unexpected SDK download parameters");
      progress({1,1,"dataset.info"});
      if (scenario==Scenario::Cancel) {
        // Pause the mock transfer at handoff so a short export cannot finish before cancellation.
        QMetaObject::invokeMethod(&app,[]{
          if(auto* d=qobject_cast<QDialog*>(QApplication::activeModalWidget()))d->reject();
        },Qt::BlockingQueuedConnection);
      }
      return saved.toStdString(); // The SDK may choose a different folder from the listed name.
    };
    prism_viewer::common::setChineseUi(chinese);
    bool started=false;
    QString opened;
    QTimer timeout,poll;timeout.setSingleShot(true);
    QObject::connect(&timeout,&QTimer::timeout,&app,[]{std::exit(2);});
    QObject::connect(&poll,&QTimer::timeout,&app,[&]{
      auto* dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget());if(!dialog)return;
      auto* table=dialog->findChild<QTableWidget*>("rkDatasetTable");
      auto* download=dialog->findChild<QPushButton*>("rkDatasetDownload");
      auto* formats=dialog->findChild<QComboBox*>("rkDatasetFormat");
      if(!table||table->rowCount()!=4||!download||!download->isEnabled())return;
      if (!started) {
        auto* folder=dialog->findChild<QLineEdit*>("rkDatasetFolder");
        if(!folder||!formats||formats->count()!=4||formats->currentIndex()!=0||
           !formats->itemText(1).contains("ROS1")||!formats->itemText(2).contains("ROS2")||
           !formats->itemText(3).contains("PNG")||table->currentRow()!=0||table->columnCount()!=4||
           dialog->findChild<QLineEdit*>("rkDatasetAddress")) {dialog->reject();return;}
        table->selectRow(row);folder->setText(settings.path());
        if(scenario!=Scenario::Original)formats->setCurrentIndex(3);
        const auto prefix=qEnvironmentVariable("PRISM_RK_DIALOG_SCREENSHOT");
        if((b8g2||scenario==Scenario::Jpeg)&&!prefix.isEmpty()&&!dialog->grab().save(prefix+(chinese?"-zh.png":"-en.png"))) {
          dialog->reject();return;
        }
        started=true;download->click();return;
      }
      auto* open=dialog->findChild<QPushButton*>("rkDatasetOpen");
      auto* status=dialog->findChild<QLabel*>("rkDatasetStatus");
      if(!open||!open->isEnabled()||!status||!QDir::fromNativeSeparators(status->text()).contains(saved)) {
        if(status)std::cerr<<status->text().toStdString()<<'\n';
        dialog->reject();return;
      }
      if ((scenario==Scenario::Cancel&&!status->text().contains("cancelled")) ||
          (missing&&!status->text().contains("PNG export failed")) ||
          ((b8g2||scenario==Scenario::Jpeg)&&!QDir::fromNativeSeparators(status->text()).contains(output))) {
        dialog->reject();return;
      }
      open->click();
    });
    QTimer::singleShot(0,&app,[]{auto* d=QApplication::activeModalWidget();if(d)d->findChild<QPushButton*>("rkDatasetRefresh")->click();});
    timeout.start(60000);poll.start(50);
    prism_viewer::ui::showRkDatasetDialog(nullptr,access,[&](const QString& path){opened=path;});
    if(opened!=saved||contents(saved)!=original)return 3;
    if(missing||scenario==Scenario::Cancel||scenario==Scenario::Original) {
      if(QDir(output).exists())return 4;
      continue;
    }
    const QString folder=output+"/camera0/";
    const QString name="00000000_1000000.png";
    if(!readFile(folder+"frames.csv").contains(name.toUtf8())||!readFile(folder+name).startsWith("\x89PNG"))return 5;
    const QImage png(folder+name);
    if(b8g2) {
      if(png.size()!=QSize(5120,3072)||png.pixel(0,0)!=qRgb(0x83,0x83,0x83))return 6;
    } else {
      const QImage jpeg(saved+"/frame.jpg");
      if(png.isNull()||png.size()!=jpeg.size()||png.pixel(0,0)!=jpeg.pixel(0,0))return 7;
    }
  }
  std::cout<<"PASS RK dataset dialog: 413 JPEG, 415 B8G2, raw only, cancellation and error recovery\n";return 0;
}
