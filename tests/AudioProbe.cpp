#include "AudioEngine.h"
#include <QCoreApplication>
#include <QTextStream>
#include <QTimer>
#include <QSet>

int main(int argc,char **argv)
{
    QCoreApplication app(argc,argv);
    AudioEngine engine;
    QTextStream out(stdout);
    auto devices=engine.devices();
    for(const auto &device:devices) out << device.api << " | " << device.name << " | " << device.channels << " inputs\n";
    out.flush();
    auto args=app.arguments();
    if(!args.contains("--capture")) return 0;
    int at=args.indexOf("--capture");
    QString filter=at+1<args.size()?args[at+1]:"WASAPI";
    QString deviceFilter=at+2<args.size()?args[at+2]:QString{};
    int offset=at+3<args.size()?args[at+3].toInt():0;
    QVector<SourceConfig> sources;
    for(const auto &device:devices) {
        if(!device.api.contains(filter,Qt::CaseInsensitive) || !device.name.contains(deviceFilter,Qt::CaseInsensitive)) continue;
        SourceConfig source; source.api=device.api; source.device=device.name; source.channels=std::min(2,device.channels); source.firstChannel=offset; source.name="Probe";
        sources.append(source);
        if(device.channels>=offset+2) { source.id=newId(); source.name="Shared-device probe"; if(device.channels>=offset+4) source.firstChannel+=2; sources.append(source); }
        break;
    }
    if(sources.isEmpty()) { out << "No matching input device.\n"; return 2; }
    quint64 bytes=0; QSet<QString> received;
    QObject::connect(&engine,&AudioEngine::audio,&app,[&](const QString &id,const QByteArray &pcm) { bytes+=pcm.size(); received.insert(id); });
    QObject::connect(&engine,&AudioEngine::warning,&app,[&](const QString &message) { out << message << '\n'; });
    QString error;
    if(!engine.start(sources,&error)) { out << error << '\n'; return 1; }
    out << "Capturing " << sources.size() << " source(s), no recording or network output, at " << engine.rate(sources[0].id) << " Hz\n"; out.flush();
    QTimer::singleShot(2000,&app,[&] {
        engine.stop();
        if(!engine.start(sources,&error)) { out << error << '\n'; app.exit(1); return; }
        QTimer::singleShot(1000,&app,[&] {
            engine.stop(); out << "Received " << bytes << " PCM bytes across " << received.size() << " sources; stop/restart completed.\n"; out.flush();
            app.exit(received.size()==sources.size() && bytes>0 ? 0 : 1);
        });
    });
    return app.exec();
}
