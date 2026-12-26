#include "MainWindow.h"
#include "AudioEngine.h"
#include "Encoder.h"
#include "Meter.h"
#include <QtWidgets>
#include <QStandardPaths>

namespace {
QPushButton *button(const QString &text, QBoxLayout *layout, const std::function<void()> &action)
{
    auto *b = new QPushButton(text); layout->addWidget(b); QObject::connect(b, &QPushButton::clicked, b, action); return b;
}
QSpinBox *spin(int minimum, int maximum, int value)
{
    auto *s = new QSpinBox; s->setRange(minimum, maximum); s->setValue(value); return s;
}
QComboBox *choices(const QStringList &items, const QString &value)
{
    auto *c = new QComboBox; c->addItems(items); c->setCurrentText(value); return c;
}
bool finishDialog(QDialog &dialog, QFormLayout *layout, const std::function<QString()> &apply)
{
    auto *error = new QLabel; error->setWordWrap(true); error->setStyleSheet("color:#ff7e8a"); layout->addRow(error);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel); layout->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        QString message = apply();
        if (message.isEmpty()) dialog.accept(); else error->setText(message);
    });
    return dialog.exec() == QDialog::Accepted;
}
}

MainWindow::MainWindow() : engine_(new AudioEngine(this))
{
    setWindowTitle("MultiCastrr"); resize(1250, 840);
    setStyleSheet(R"(
        QMainWindow,QDialog { background:#151920; color:#dfe6f1; }
        QWidget { color:#dfe6f1; font-family:'Segoe UI'; font-size:12px; }
        QMenuBar,QMenu,QStatusBar { background:#1d232d; }
        QPushButton { background:#2a3443; border:1px solid #3a485d; border-radius:5px; padding:7px 13px; }
        QPushButton:hover { background:#364960; }
        QPushButton:checked { background:#276e56; }
        QLineEdit,QSpinBox,QDoubleSpinBox,QComboBox,QTableWidget,QPlainTextEdit { background:#10151c; border:1px solid #354154; padding:5px; selection-background-color:#2b665a; }
        QHeaderView::section { background:#252e3b; padding:7px; border:0; }
        QGroupBox { border:1px solid #344052; border-radius:6px; margin-top:12px; padding-top:12px; }
        QGroupBox::title { subcontrol-origin:margin; left:10px; }
        QScrollArea { border:0; }
        QCheckBox { spacing:7px; }
    )");
    auto *file = menuBar()->addMenu("&File");
    file->addAction("New", this, [this] {
        if (!structuralEditAllowed() || !confirmDiscard()) return;
        engine_->stop(); config_={}; path_.clear(); rebuild(); markDirty();
    }, QKeySequence::New);
    file->addAction("Open…", this, &MainWindow::open, QKeySequence::Open);
    file->addAction("Save", this, [this] { save(); }, QKeySequence::Save);
    file->addAction("Save As…", this, [this] { save(true); }, QKeySequence::SaveAs);
    file->addSeparator();
    file->addAction("FFmpeg executable…", this, [this] {
        if (!structuralEditAllowed()) return;
        auto path = QFileDialog::getOpenFileName(this, "Choose FFmpeg", {}, "FFmpeg (ffmpeg.exe)");
        if (!path.isEmpty()) { config_.ffmpeg=path; markDirty(); }
    });
    file->addSeparator(); file->addAction("Exit", this, &QWidget::close);
    auto *help = menuBar()->addMenu("Help");
    help->addAction("About", this, [this] { QMessageBox::about(this, "MultiCastrr", "MultiCastrr 0.1.0\nWindows Icecast source client\nMP3 · AAC-LC · Ogg Vorbis · Ogg Opus\n\nCapture: PortAudio with ASIO. Encoding: FFmpeg.\nPasswords are encrypted for this Windows user and machine.\nConnections never start automatically.\nNow-playing updates use Icecast's metadata API; support depends on server and stream format."); });
    auto *central = new QWidget; setCentralWidget(central);
    auto *layout = new QVBoxLayout(central); layout->setSpacing(12);
    auto *toolbar = new QHBoxLayout;
    auto *brand = new QLabel("MULTI<span style='color:#50dfa4'>CASTRR</span>"); brand->setStyleSheet("font-size:25px;font-weight:700;"); toolbar->addWidget(brand);
    toolbar->addStretch();
    monitor_=button("Monitor inputs", toolbar, [this] { toggleMonitor(); });
    button("Connect all", toolbar, [this] { for (int i=0;i<config_.outputs.size();++i) connectOutput(i); });
    button("Disconnect all", toolbar, [this] { disconnectAll(); });
    layout->addLayout(toolbar);
    auto *sourceBar = new QHBoxLayout; sourceBar->addWidget(new QLabel("AUDIO SOURCES")); sourceBar->addStretch();
    button("+ Add source", sourceBar, [this] { editSource(); }); layout->addLayout(sourceBar);
    auto *scroll = new QScrollArea; scroll->setWidgetResizable(true); scroll->setMinimumHeight(350);
    auto *stripContainer = new QWidget; strips_=new QHBoxLayout(stripContainer); strips_->setAlignment(Qt::AlignLeft); scroll->setWidget(stripContainer); layout->addWidget(scroll, 3);
    auto *outputBar = new QHBoxLayout; outputBar->addWidget(new QLabel("ICECAST ENCODERS")); outputBar->addStretch();
    button("+ Add", outputBar, [this] { editOutput(); });
    button("Edit", outputBar, [this] { editOutput(selectedOutput()); });
    button("Duplicate", outputBar, [this] { duplicateOutput(); });
    button("Remove", outputBar, [this] { removeOutput(); });
    button("Connect", outputBar, [this] { connectOutput(selectedOutput()); });
    button("Disconnect", outputBar, [this] { int i=selectedOutput(); if(i>=0) encoders_.value(config_.outputs[i].id)->stop(); });
    layout->addLayout(outputBar);
    outputs_=new QTableWidget(0,8); outputs_->setHorizontalHeaderLabels({"Encoder","Source","Destination","Format","Status","Uptime","Sent","Now playing"});
    outputs_->setSelectionBehavior(QAbstractItemView::SelectRows); outputs_->setSelectionMode(QAbstractItemView::SingleSelection); outputs_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    outputs_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents); outputs_->horizontalHeader()->setStretchLastSection(true);
    outputs_->setMinimumHeight(150); layout->addWidget(outputs_,2);
    connect(outputs_, &QTableWidget::cellDoubleClicked, this, [this](int row,int) { editOutput(row); });
    auto *metadataBar=new QHBoxLayout; auto *title=new QLineEdit; title->setPlaceholderText("Now-playing title for selected encoder"); metadataBar->addWidget(title);
    button("Update title", metadataBar, [this,title] {
        int i=selectedOutput(); if(i<0) return;
        QString value=title->text().left(1024); value.remove('\r'); value.remove('\n');
        config_.outputs[i].title=value; encoders_[config_.outputs[i].id]->setTitle(value); markDirty(); refreshStatus();
    }); layout->addLayout(metadataBar);
    log_=new QPlainTextEdit; log_->setReadOnly(true); log_->setMaximumBlockCount(400); log_->setMaximumHeight(110); layout->addWidget(log_);
    summary_=new QLabel; statusBar()->addPermanentWidget(summary_,1);
    connect(engine_, &AudioEngine::levels, this, [this](const QString &id,float left,float right) { if(meters_.contains(id)) meters_[id]->levels(left,right); });
    connect(engine_, &AudioEngine::audio, this, [this](const QString &id,const QByteArray &pcm) {
        for(auto *e:encoders_) if(e->config().sourceId==id) e->feed(pcm);
    });
    connect(engine_, &AudioEngine::warning, this, &MainWindow::log);
    QSettings settings;
    path_=settings.value("lastConfig").toString(); restoreGeometry(settings.value("geometry").toByteArray());
    if(!path_.isEmpty()) {
        QString error;
        if(!loadConfig(path_, &config_, &error)) { log("Configuration not loaded: "+error); path_.clear(); }
    }
    rebuild();
    auto *timer=new QTimer(this); timer->setInterval(500); connect(timer,&QTimer::timeout,this,&MainWindow::refreshStatus); timer->start();
    log("Ready. Add sources and encoders, monitor inputs, then connect. No automatic broadcast connections.");
    if(findFfmpeg(config_.ffmpeg).isEmpty()) log("FFmpeg not found. Choose it from File → FFmpeg executable.");
}

MainWindow::~MainWindow() { disconnectAll(); engine_->stop(); }

bool MainWindow::anyActive() const { for(auto *e:encoders_) if(e->active()) return true; return false; }
bool MainWindow::structuralEditAllowed()
{
    if(!anyActive()) return true;
    QMessageBox::information(this,"Encoders active","Disconnect all encoders before changing source routing, encoder settings or configurations."); return false;
}
void MainWindow::markDirty() { dirty_=true; setWindowTitle("MultiCastrr — "+(path_.isEmpty()?"Untitled":QFileInfo(path_).fileName())+" *"); }
void MainWindow::log(const QString &message) { log_->appendPlainText(QTime::currentTime().toString("HH:mm:ss")+"  "+message); }
int MainWindow::selectedOutput() const { return outputs_->currentRow(); }

void MainWindow::rebuild()
{
    engine_->stop(); monitor_->setText("Monitor inputs");
    qDeleteAll(encoders_); encoders_.clear(); meters_.clear();
    while(auto *item=strips_->takeAt(0)) { delete item->widget(); delete item; }
    for(int i=0;i<config_.sources.size();++i) {
        const auto &s=config_.sources[i];
        auto *strip=new QGroupBox(s.name); strip->setFixedWidth(180); auto *v=new QVBoxLayout(strip);
        auto *device=new QLabel(s.api+"\n"+s.device+QString("\nInput %1%2").arg(s.firstChannel+1).arg(s.channels==2 ? "–"+QString::number(s.firstChannel+2):" (mono)"));
        device->setWordWrap(true); device->setToolTip(device->text()); v->addWidget(device);
        auto *meter=new Meter(s.channels); meters_.insert(s.id,meter); v->addWidget(meter,1);
        auto *gain=new QDoubleSpinBox; gain->setRange(-60,20); gain->setSuffix(" dB"); gain->setValue(s.gainDb); gain->setSingleStep(0.5); v->addWidget(gain);
        auto *mute=new QCheckBox("Mute"); mute->setChecked(s.muted); v->addWidget(mute);
        connect(gain,qOverload<double>(&QDoubleSpinBox::valueChanged),this,[this,i,mute](double value) { config_.sources[i].gainDb=value; engine_->setGain(config_.sources[i].id,value,mute->isChecked()); markDirty(); });
        connect(mute,&QCheckBox::toggled,this,[this,i,gain](bool muted) { config_.sources[i].muted=muted; engine_->setGain(config_.sources[i].id,gain->value(),muted); markDirty(); });
        button("Routing…",v,[this,i]{ editSource(i); });
        button("Remove",v,[this,i]{ if(structuralEditAllowed()) {
            for(const auto &o:config_.outputs) if(o.sourceId==config_.sources[i].id) { QMessageBox::information(this,"Source in use","Remove or reroute encoders using this source first."); return; }
            config_.sources.removeAt(i); rebuild(); markDirty();
        }});
        strips_->addWidget(strip);
    }
    if(config_.sources.isEmpty()) { auto *hint=new QLabel("Add an audio source to select an API, device and input channels.\nA single device capture is shared by all its sources and encoders."); strips_->addWidget(hint); }
    outputs_->setRowCount(config_.outputs.size());
    for(int row=0;row<config_.outputs.size();++row) {
        auto &o=config_.outputs[row]; auto *encoder=new Encoder(o,this); encoders_.insert(o.id,encoder);
        connect(encoder,&Encoder::message,this,&MainWindow::log);
        connect(encoder,&Encoder::changed,this,&MainWindow::refreshStatus);
        for(int column=0;column<8;++column) outputs_->setItem(row,column,new QTableWidgetItem);
    }
    if(outputs_->rowCount()) outputs_->selectRow(0);
    refreshStatus();
}

void MainWindow::editSource(int index)
{
    if(!structuralEditAllowed()) return;
    SourceConfig next=index>=0 ? config_.sources[index] : SourceConfig{};
    if(index<0 && !config_.sources.isEmpty()) {
        const auto &last=config_.sources.last(); next.api=last.api; next.device=last.device; next.firstChannel=last.firstChannel+last.channels;
    }
    auto devices=engine_->devices();
    QDialog dialog(this); dialog.setWindowTitle(index<0?"Add audio source":"Source routing"); dialog.resize(510,300); auto *form=new QFormLayout(&dialog);
    auto *name=new QLineEdit(next.name); form->addRow("Name",name);
    QStringList apis; for(const auto &d:devices) if(!apis.contains(d.api)) apis.append(d.api);
    auto *api=choices(apis,next.api); form->addRow("Windows audio API",api);
    auto *device=new QComboBox; device->setMinimumWidth(300); form->addRow("Input device",device);
    auto *channels=choices({"Mono","Stereo"},next.channels==1?"Mono":"Stereo"); form->addRow("Channels",channels);
    auto *first=spin(1,1024,next.firstChannel+1); form->addRow("First physical channel (1-based)",first);
    auto populate=[&] {
        device->clear();
        for(const auto &d:devices) if(d.api==api->currentText()) device->addItem(d.name,d.channels);
        int at=device->findText(next.device); if(at>=0) device->setCurrentIndex(at);
    };
    populate(); connect(api,&QComboBox::currentTextChanged,&dialog,[&]{populate();});
    auto *note=new QLabel("ASIO: use one device with as many channel pairs as needed. Capture opens on the GUI thread; full-duplex fallback outputs silence."); note->setWordWrap(true); form->addRow(note);
    if(!finishDialog(dialog,form,[&] {
        next.name=name->text().trimmed(); next.api=api->currentText(); next.device=device->currentText(); next.channels=channels->currentIndex()+1; next.firstChannel=first->value()-1;
        auto error=validate(next); if(!error.isEmpty()) return error;
        if(next.firstChannel+next.channels>device->currentData().toInt()) return QString("Selected channels exceed the device's input count.");
        return QString{};
    })) return;
    if(index<0) config_.sources.append(next); else config_.sources[index]=next;
    rebuild(); markDirty();
}

void MainWindow::editOutput(int index)
{
    if(!structuralEditAllowed()) return;
    if(config_.sources.isEmpty()) { QMessageBox::information(this,"No sources","Add an audio source first."); return; }
    OutputConfig next=index>=0 ? config_.outputs[index] : OutputConfig{};
    QDialog dialog(this); dialog.setWindowTitle(index<0?"Add Icecast encoder":"Encoder settings"); dialog.resize(560,650);
    auto *outer=new QVBoxLayout(&dialog); auto *tabs=new QTabWidget; outer->addWidget(tabs);
    auto page=[&](const QString &label) { auto *w=new QWidget; tabs->addTab(w,label); return new QFormLayout(w); };
    auto *connection=page("Connection");
    auto *name=new QLineEdit(next.name); connection->addRow("Encoder name",name);
    auto *source=new QComboBox; for(const auto &s:config_.sources) source->addItem(s.name,s.id);
    int selected=source->findData(next.sourceId); source->setCurrentIndex(std::max(0,selected)); connection->addRow("Audio source",source);
    auto *host=new QLineEdit(next.host); connection->addRow("Hostname (no protocol)",host);
    auto *port=spin(1,65535,next.port); connection->addRow("Port",port);
    auto *tls=new QCheckBox("TLS (verify server certificate)"); tls->setChecked(next.tls); connection->addRow(tls);
    auto *mount=new QLineEdit(next.mount); connection->addRow("Mount path",mount);
    auto *user=new QLineEdit(next.username); connection->addRow("Username",user);
    auto *password=new QLineEdit(next.password); password->setEchoMode(QLineEdit::Password); connection->addRow("Password",password);
    auto *security=new QLabel("Without TLS, audio and source credentials travel unencrypted. Saved passwords are protected by Windows DPAPI for this user and machine."); security->setWordWrap(true); connection->addRow(security);
    auto *reconnect=new QCheckBox("Automatically reconnect after a failure"); reconnect->setChecked(next.reconnect); connection->addRow(reconnect);
    auto *delay=spin(1,300,next.reconnectSeconds); delay->setSuffix(" seconds"); connection->addRow("Retry delay",delay);
    auto *encoding=page("Encoding");
    auto *codec=choices({"MP3","AAC","Vorbis","Opus"},next.codec); encoding->addRow("Codec",codec);
    auto *bitrate=spin(32,320,next.bitrate); bitrate->setSuffix(" kbps"); encoding->addRow("Bitrate",bitrate);
    auto *rate=choices({"32000","44100","48000"},QString::number(next.sampleRate)); encoding->addRow("Sample rate",rate);
    auto *channels=choices({"Mono","Stereo"},next.channels==1?"Mono":"Stereo"); encoding->addRow("Output channels",channels);
    connect(codec,&QComboBox::currentTextChanged,&dialog,[=](const QString &value){ if(value=="Opus") rate->setCurrentText("48000"); });
    auto *encodingNote=new QLabel("AAC is AAC-LC in ADTS, not legacy HE-AAC/AAC+. Vorbis and Opus use Ogg. FFmpeg must include libmp3lame, aac, libvorbis and libopus encoders."); encodingNote->setWordWrap(true); encoding->addRow(encodingNote);
    auto *station=page("Station / metadata");
    auto *stationName=new QLineEdit(next.stationName); station->addRow("Station name",stationName);
    auto *description=new QLineEdit(next.description); station->addRow("Description",description);
    auto *genre=new QLineEdit(next.genre); station->addRow("Genre",genre);
    auto *website=new QLineEdit(next.website); station->addRow("Website",website);
    auto *publicStream=new QCheckBox("Public directory listing"); publicStream->setChecked(next.publicStream); station->addRow(publicStream);
    auto *title=new QLineEdit(next.title); station->addRow("Initial / manual title",title);
    auto *metadataMode=choices({"Manual","Text file","HTTP text"},next.metadataMode); station->addRow("Title source",metadataMode);
    auto *metadataLocation=new QLineEdit(next.metadataLocation); station->addRow("UTF-8 file path or HTTP(S) URL",metadataLocation);
    auto *browse=new QPushButton("Browse text file…"); station->addRow(browse);
    connect(browse,&QPushButton::clicked,&dialog,[&] { auto path=QFileDialog::getOpenFileName(&dialog,"Now-playing text file"); if(!path.isEmpty()) { metadataLocation->setText(path); metadataMode->setCurrentText("Text file"); } });
    auto *metadataSeconds=spin(2,300,next.metadataSeconds); metadataSeconds->setSuffix(" seconds"); station->addRow("Poll interval",metadataSeconds);
    auto *metadataNote=new QLabel("Live title updates use /admin/metadata with source credentials. Server and format support varies, especially for Ogg. Initial titles are also placed in encoder metadata."); metadataNote->setWordWrap(true); station->addRow(metadataNote);
    auto *bottom=new QFormLayout; outer->addLayout(bottom);
    if(!finishDialog(dialog,bottom,[&] {
        next.name=name->text().trimmed(); next.sourceId=source->currentData().toString(); next.host=host->text().trimmed(); next.port=port->value(); next.tls=tls->isChecked(); next.mount=mount->text(); next.username=user->text(); next.password=password->text();
        next.codec=codec->currentText(); next.bitrate=bitrate->value(); next.sampleRate=rate->currentText().toInt(); next.channels=channels->currentIndex()+1; next.reconnect=reconnect->isChecked(); next.reconnectSeconds=delay->value();
        next.stationName=stationName->text(); next.description=description->text(); next.genre=genre->text(); next.website=website->text(); next.publicStream=publicStream->isChecked(); next.title=title->text();
        next.metadataMode=metadataMode->currentText(); next.metadataLocation=metadataLocation->text(); next.metadataSeconds=metadataSeconds->value();
        return validate(next);
    })) return;
    if(index<0) config_.outputs.append(next); else config_.outputs[index]=next;
    rebuild(); markDirty();
}

void MainWindow::removeOutput()
{
    int i=selectedOutput(); if(i<0 || !structuralEditAllowed()) return;
    config_.outputs.removeAt(i); rebuild(); markDirty();
}
void MainWindow::duplicateOutput()
{
    int i=selectedOutput(); if(i<0 || !structuralEditAllowed()) return;
    auto copy=config_.outputs[i]; copy.id=newId(); copy.name+=" copy";
    config_.outputs.append(copy); rebuild(); markDirty(); editOutput(config_.outputs.size()-1);
}
void MainWindow::toggleMonitor()
{
    if(engine_->running()) {
        if(anyActive()) { QMessageBox::information(this,"Encoders active","Disconnect all encoders before stopping capture."); return; }
        engine_->stop(); monitor_->setText("Monitor inputs"); return;
    }
    QString error;
    if(!engine_->start(config_.sources,&error)) { log(error); QMessageBox::warning(this,"Audio input",error); return; }
    monitor_->setText("Stop monitoring"); log("Input monitoring active.");
}
void MainWindow::connectOutput(int index)
{
    if(index<0 || index>=config_.outputs.size()) return;
    auto &output=config_.outputs[index]; auto *encoder=encoders_[output.id]; if(encoder->active()) return;
    auto ffmpeg=findFfmpeg(config_.ffmpeg);
    if(ffmpeg.isEmpty()) { log("FFmpeg unavailable. Choose the executable from the File menu."); return; }
    if(!engine_->running()) toggleMonitor();
    if(!engine_->running()) return;
    for(const auto &s:config_.sources) if(s.id==output.sourceId) { encoder->start(engine_->rate(s.id),s.channels,ffmpeg); break; }
}
void MainWindow::disconnectAll() { for(auto *e:encoders_) e->stop(); }

void MainWindow::refreshStatus()
{
    int live=0,active=0;
    for(int row=0;row<config_.outputs.size();++row) {
        const auto &o=config_.outputs[row]; auto *e=encoders_.value(o.id); if(!e || !outputs_->item(row,0)) continue;
        QString sourceName; for(const auto &s:config_.sources) if(s.id==o.sourceId) sourceName=s.name;
        QString destination=QString("%1:%2%3%4").arg(o.host).arg(o.port).arg(o.mount).arg(o.tls?" (TLS)":"");
        qint64 sec=e->elapsedSeconds();
        QStringList values{o.name,sourceName,destination,QString("%1 · %2k · %3 Hz · %4").arg(o.codec).arg(o.bitrate).arg(o.sampleRate).arg(o.channels==2?"Stereo":"Mono"),e->status(),QString("%1:%2:%3").arg(sec/3600,2,10,QChar('0')).arg((sec/60)%60,2,10,QChar('0')).arg(sec%60,2,10,QChar('0')),QString::number(e->sent()/1048576.,'f',2)+" MiB",e->config().title};
        for(int col=0;col<values.size();++col) { outputs_->item(row,col)->setText(values[col]); outputs_->item(row,col)->setToolTip(values[col]); }
        outputs_->item(row,4)->setForeground(e->live()?QColor("#50dfa4"):e->active()?QColor("#edc56b"):QColor("#aab5c4"));
        live+=e->live(); active+=e->active();
    }
    summary_->setText(QString("%1 sources  |  %2 / %3 streaming  |  %4 pending  |  Capture %5").arg(config_.sources.size()).arg(live).arg(config_.outputs.size()).arg(active-live).arg(engine_->running()?"ON":"OFF"));
}

bool MainWindow::save(bool choosePath)
{
    QString target=path_;
    if(choosePath || target.isEmpty()) target=QFileDialog::getSaveFileName(this,"Save configuration",target,"MultiCastrr (*.mcast.json)");
    if(target.isEmpty()) return false;
    if(!target.endsWith(".mcast.json",Qt::CaseInsensitive)) target+=".mcast.json";
    QString error;
    if(!saveConfig(target,config_,&error)) { QMessageBox::warning(this,"Save failed",error); return false; }
    path_=target; dirty_=false; QSettings().setValue("lastConfig",path_); setWindowTitle("MultiCastrr — "+QFileInfo(path_).fileName()); log("Configuration saved."); return true;
}
bool MainWindow::confirmDiscard()
{
    if(!dirty_) return true;
    auto result=QMessageBox::question(this,"Unsaved configuration","Save changes?",QMessageBox::Save|QMessageBox::Discard|QMessageBox::Cancel,QMessageBox::Save);
    return result==QMessageBox::Discard || (result==QMessageBox::Save && save());
}
void MainWindow::open()
{
    if(!structuralEditAllowed() || !confirmDiscard()) return;
    auto target=QFileDialog::getOpenFileName(this,"Open configuration",{},"MultiCastrr (*.mcast.json)"); if(target.isEmpty()) return;
    AppConfig next; QString error;
    if(!loadConfig(target,&next,&error)) { QMessageBox::warning(this,"Open failed",error); return; }
    config_=next; path_=target; dirty_=false; rebuild(); QSettings().setValue("lastConfig",path_); setWindowTitle("MultiCastrr — "+QFileInfo(path_).fileName());
}
void MainWindow::closeEvent(QCloseEvent *event)
{
    if(anyActive() && QMessageBox::question(this,"Stop broadcasting?","Closing MultiCastrr disconnects all streams. Continue?")!=QMessageBox::Yes) { event->ignore(); return; }
    if(!confirmDiscard()) { event->ignore(); return; }
    disconnectAll(); engine_->stop(); QSettings().setValue("geometry",saveGeometry()); event->accept();
}
