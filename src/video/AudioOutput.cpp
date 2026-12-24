#include "AudioOutput.h"
#include "VideoChannel.h"
#include <QtEndian>
#include <array>
#ifdef CAMERA_SDL2
#include <SDL_audio.h>
#include <SDL.h>
#endif

namespace media {
namespace {
// FFmpeg is asked for stereo, signed 16-bit little-endian, at 48 kHz.
constexpr int blockBytes = 480 * 4; // 10 ms
constexpr int maxPending = blockBytes * 25;
} // namespace
class Mixer {
  public:
    static std::shared_ptr<Mixer> acquire() {
        static std::weak_ptr<Mixer> audio;
        auto result = audio.lock();
        if (!result) {
            result = std::make_shared<Mixer>();
            audio = result;
        }
        return result;
    }
    Mixer() {
#ifdef CAMERA_SDL2
        initialized = SDL_InitSubSystem(SDL_INIT_AUDIO) == 0;
        if (!initialized)
            return;
        SDL_AudioSpec format{};
        format.freq = 48000;
        format.channels = 2;
        format.format = AUDIO_S16LSB;
        format.samples = 512;
        device = SDL_OpenAudioDevice(nullptr, 0, &format, nullptr, 0);
        if (!device)
            return;
        SDL_PauseAudioDevice(device, 0);
#else
        // FFplay gets only decoded PCM. It has no URL, headers or camera credentials.
        const auto binary = tool("ffplay");
        if (binary.isEmpty())
            return;
        player.setProcessEnvironment(toolEnvironment());
        player.setStandardErrorFile(QProcess::nullDevice());
        player.setStandardOutputFile(QProcess::nullDevice());
        player.start(binary, {"-nodisp", "-autoexit", "-loglevel", "error", "-probesize", "32",
                              "-analyzeduration", "1", "-f", "wav", "-i", "pipe:0"});
        if (player.state() == QProcess::NotRunning)
            return;
        // A streaming PCM WAV header also works on older FFplay versions without -ch_layout.
        player.write(QByteArray::fromHex("52494646ffffffff57415645666d74201000000001000200"
                                         "80bb000000ee02000400100064617461ffffffff"));
#endif
        timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&timer, &QTimer::timeout, &timer, [this] { pump(); });
        timer.start(10);
    }
    ~Mixer() {
        timer.stop();
#ifdef CAMERA_SDL2
        if (device)
            SDL_CloseAudioDevice(device);
        if (initialized)
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
#else
        if (player.state() != QProcess::NotRunning) {
            player.kill();
            player.waitForFinished(300);
        }
#endif
    }
    bool ready() const {
#ifdef CAMERA_SDL2
        return device && SDL_GetAudioDeviceStatus(device) == SDL_AUDIO_PLAYING && timer.isActive();
#else
        return player.state() != QProcess::NotRunning && timer.isActive();
#endif
    }
    QList<AudioOutput *> tracks;

  private:
    void pump() {
        // Keep the device queue short so mute, pause and channel changes take effect quickly.
#ifdef CAMERA_SDL2
        const int backlog = int(SDL_GetQueuedAudioSize(device));
#else
        const int backlog = int(player.bytesToWrite());
#endif
        for (int queued = backlog; queued < 3 * blockBytes; queued += blockBytes) {
            std::array<int, blockBytes / 2> mixed{};
            bool haveBlock = false;
            for (auto *track : tracks) {
                if (track->pending.size() < blockBytes)
                    continue;
                haveBlock = true;
                for (int i = 0; i < int(mixed.size()); ++i)
                    mixed[i] +=
                        qFromLittleEndian<qint16>(track->pending.constData() + 2 * i) * track->gain / 100;
                track->pending.remove(0, blockBytes);
                track->submitted += blockBytes;
            }
            if (!haveBlock)
                return;
            std::array<char, blockBytes> buffer;
            for (int i = 0; i < int(mixed.size()); ++i)
                qToLittleEndian<qint16>(qBound(-32768, mixed[i], 32767), buffer.data() + 2 * i);
#ifdef CAMERA_SDL2
            if (SDL_QueueAudio(device, buffer.data(), blockBytes) != 0) {
#else
            if (player.write(buffer.data(), blockBytes) != blockBytes) {
#endif
                timer.stop();
                return;
            }
        }
    }
    QTimer timer;
#ifdef CAMERA_SDL2
    bool initialized = false;
    SDL_AudioDeviceID device = 0;
#else
    QProcess player;
#endif
};

AudioOutput::~AudioOutput() {
    stop();
}

void AudioOutput::stop() {
    if (output) {
        output->tracks.removeAll(this);
        output.reset();
    }
    pending.clear();
    failed = false;
    submitted = 0;
}

void AudioOutput::setVolume(int percent) {
    gain = qBound(0, percent, 100);
    if (!gain)
        stop();
}

bool AudioOutput::push(const QByteArray &pcm) {
    return enqueue(pcm, maxPending);
}

// Alerts are finite clips. Never drop their beginning as we would for stale live audio.
bool AudioOutput::queueAlert(const QByteArray &pcm) {
    if (pcm.isEmpty() || pcm.size() > 1000 * blockBytes || pcm.size() % blockBytes != 0 || !gain)
        return false;
    if (failed)
        stop();
    return enqueue(pcm, int(pcm.size()) + maxPending);
}

bool AudioOutput::enqueue(const QByteArray &pcm, int capacity) {
    if (gain == 0 || failed || pcm.isEmpty())
        return true;
    if (!output) {
        output = Mixer::acquire();
        output->tracks.append(this);
    }
    if (!output->ready()) {
        stop();
        failed = true;
        return false;
    }
    pending.append(pcm);
    if (pending.size() > capacity)
        pending.remove(0, pending.size() - capacity);
    return true;
}
} // namespace media
