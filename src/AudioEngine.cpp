#include "AudioEngine.h"
#include <QMap>
#include <QSet>
#include <algorithm>

AudioEngine::Group::~Group()
{
    if (stream) { Pa_StopStream(stream); Pa_CloseStream(stream); }
}

AudioEngine::AudioEngine(QObject *parent) : QObject(parent)
{
    auto err = Pa_Initialize();
    initialized_ = err == paNoError;
    if (!initialized_) initError_ = QString::fromLocal8Bit(Pa_GetErrorText(err));
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(20);
    connect(&timer_, &QTimer::timeout, this, &AudioEngine::pump);
}

AudioEngine::~AudioEngine() { stop(); if (initialized_) Pa_Terminate(); }

QVector<InputDevice> AudioEngine::devices() const
{
    QVector<InputDevice> result;
    if (!initialized_) return result;
    for (int i = 0; i < Pa_GetDeviceCount(); ++i) {
        const auto *d = Pa_GetDeviceInfo(i);
        const auto *api = d ? Pa_GetHostApiInfo(d->hostApi) : nullptr;
        if (d && api && d->maxInputChannels > 0)
            result.append({i, QString::fromLocal8Bit(api->name), QString::fromLocal8Bit(d->name), d->maxInputChannels});
    }
    return result;
}

bool AudioEngine::start(const QVector<SourceConfig> &configs, QString *error)
{
    stop();
    if (!initialized_) { *error = "PortAudio initialization failed: " + initError_; return false; }
    if (configs.isEmpty()) { *error = "Add an audio source first."; return false; }
    QMap<int, Group *> groups;
    QSet<int> asioDevices;
    auto available = devices();
    for (const auto &config : configs) {
        *error = validate(config);
        if (!error->isEmpty()) { stop(); return false; }
        int device = -1;
        for (const auto &d : available)
            if (d.api == config.api && d.name == config.device) { device = d.index; break; }
        const auto *info = Pa_GetDeviceInfo(device);
        if (!info || config.firstChannel + config.channels > info->maxInputChannels) {
            *error = config.name + ": device is missing or channel range is unavailable."; stop(); return false;
        }
        if (Pa_GetHostApiInfo(info->hostApi)->type == paASIO) asioDevices.insert(device);
        if (!groups.contains(device)) {
            groups_.push_back(std::make_unique<Group>());
            groups.insert(device, groups_.back().get());
        }
        sources_.push_back(std::make_unique<Source>(config));
        groups[device]->sources.push_back(sources_.back().get());
    }
    if (asioDevices.size() > 1) { *error = "Only one ASIO device can be open at a time. Use separate channels on the same ASIO device."; stop(); return false; }
    for (auto it = groups.begin(); it != groups.end(); ++it)
        if (!open(*it.value(), it.key(), error)) { stop(); return false; }
    for (auto &g : groups_) {
        auto err = Pa_StartStream(g->stream);
        if (err != paNoError) { *error = QString::fromLocal8Bit(Pa_GetErrorText(err)); stop(); return false; }
    }
    timer_.start();
    return true;
}

bool AudioEngine::open(Group &g, int device, QString *error)
{
    auto *info = Pa_GetDeviceInfo(device);
    bool asio = Pa_GetHostApiInfo(info->hostApi)->type == paASIO;
    int end = 0;
    g.base = asio ? info->maxInputChannels : 0;
    for (auto *s : g.sources) {
        if (asio) g.base = std::min(g.base, s->config.firstChannel);
        end = std::max(end, s->config.firstChannel + s->config.channels);
    }
    g.channels = end - g.base;
    if (asio) {
        for (int c = g.base; c < end; ++c) g.selectors.push_back(c);
        g.asio.size = sizeof(g.asio); g.asio.hostApiType = paASIO; g.asio.version = 1;
        g.asio.flags = paAsioUseChannelSelectors; g.asio.channelSelectors = g.selectors.data();
    }
    PaStreamParameters in{device, g.channels, paFloat32, info->defaultLowInputLatency, asio ? &g.asio : nullptr};
    std::vector<double> rates{info->defaultSampleRate};
    for (double rate : {48000., 44100., 96000., 88200., 192000.})
        if (std::find(rates.begin(), rates.end(), rate) == rates.end()) rates.push_back(rate);
    QString last;
    for (double rate : rates) {
        for (bool duplex : {false, true}) {
            if (duplex && (!asio || info->maxOutputChannels == 0)) continue;
            g.outputChannels = duplex ? std::min(2, info->maxOutputChannels) : 0;
            PaStreamParameters out{device, g.outputChannels, paFloat32, info->defaultLowOutputLatency, nullptr};
            auto err = Pa_OpenStream(&g.stream, &in, duplex ? &out : nullptr, rate, paFramesPerBufferUnspecified, paClipOff, callback, &g);
            if (err == paNoError) {
                for (auto *s : g.sources) s->rate = rate;
                return true;
            }
            g.stream = nullptr;
            last = QString::fromLocal8Bit(Pa_GetErrorText(err));
            auto *host = Pa_GetLastHostErrorInfo();
            if (err == paUnanticipatedHostError && host && host->errorText) last += " / " + QString::fromLocal8Bit(host->errorText);
        }
    }
    *error = QString::fromLocal8Bit(info->name) + ": " + last;
    return false;
}

void AudioEngine::stop()
{
    timer_.stop();
    groups_.clear();
    for (auto &s : sources_) emit levels(s->config.id, -60, -60);
    sources_.clear();
}

double AudioEngine::rate(const QString &id) const
{
    for (auto &s : sources_) if (s->config.id == id) return s->rate;
    return 0;
}

void AudioEngine::setGain(const QString &id, double db, bool muted)
{
    for (auto &s : sources_) if (s->config.id == id) s->gain.store(muted ? 0 : float(std::pow(10, db / 20)), std::memory_order_relaxed);
}

int AudioEngine::callback(const void *input, void *output, unsigned long frames, const PaStreamCallbackTimeInfo *, PaStreamCallbackFlags flags, void *data)
{
    auto &g = *static_cast<Group *>(data);
    if (output) std::fill_n(static_cast<float *>(output), frames * g.outputChannels, 0.0f);
    if (flags & paInputOverflow) g.overflows.fetch_add(1, std::memory_order_relaxed);
    for (auto *s : g.sources) {
        auto written = s->ring.push(static_cast<const float *>(input), frames, g.channels, s->config.firstChannel - g.base, s->gain.load(std::memory_order_relaxed));
        if (written < frames) s->dropped.fetch_add(frames - written, std::memory_order_relaxed);
    }
    return paContinue;
}

void AudioEngine::pump()
{
    for (auto &g : groups_)
        if (g->overflows.exchange(0)) emit warning("Audio driver reported an input overflow.");
    float buffer[8192 * 2];
    for (auto &s : sources_) {
        float peaks[2]{};
        size_t frames;
        size_t total = 0;
        while (total < 262144 && (frames = s->ring.pop(buffer, 8192))) {
            total += frames;
            for (size_t f = 0; f < frames; ++f)
                for (int c = 0; c < s->config.channels; ++c)
                    peaks[c] = std::max(peaks[c], std::abs(buffer[f * s->config.channels + c]));
            emit audio(s->config.id, QByteArray(reinterpret_cast<const char *>(buffer), qsizetype(frames * s->config.channels * sizeof(float))));
        }
        if (total) { s->lastAudio.restart(); s->stalled = false; }
        else if (!s->stalled && s->lastAudio.elapsed() > 3000) {
            s->stalled = true;
            emit warning(s->config.name + ": driver opened but is not delivering audio callbacks. Check device/virtual driver availability.");
        }
        auto db = [](float p) { return p > 0.000001f ? 20 * std::log10(p) : -60.f; };
        emit levels(s->config.id, db(peaks[0]), db(peaks[s->config.channels == 2 ? 1 : 0]));
        if (s->dropped.exchange(0)) emit warning(s->config.name + ": capture buffer overrun; audio was dropped.");
    }
}
