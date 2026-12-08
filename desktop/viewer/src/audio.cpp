// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio.hpp"
#include "decoder.hpp"
#include <algorithm>
namespace viewer {
bool Audio::openDevice() {
    if (device_) return true;
    if (!(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO)!=0) return false;
    SDL_AudioSpec want{},have{};
    want.freq=config_.sampleRate; want.channels=Uint8(config_.channelCount); want.format=AUDIO_F32SYS;
    want.samples=Uint16(std::max(480,config_.samplesPerFrame*3));
    device_=SDL_OpenAudioDevice(nullptr,0,&want,&have,0);
    if (!device_) {recovering_=true; lastAttempt_=monotonicMs(); return false;}
    SDL_PauseAudioDevice(device_,0);
    recovering_=false;
    return true;
}
int Audio::init(const OPUS_MULTISTREAM_CONFIGURATION& c) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (decoder_ || c.channelCount!=2 || c.sampleRate!=48000 || c.samplesPerFrame<=0 || c.samplesPerFrame>5760) return -1;
    config_=c;
    int error=0;
    decoder_=opus_multistream_decoder_create(c.sampleRate,c.channelCount,c.streams,c.coupledStreams,c.mapping,&error);
    if (!decoder_ || error!=OPUS_OK) return -1;
    pcm_.resize(5760*2);
    if (enabled_) openDevice(); // unavailable audio must not abort a healthy video stream
    return 0;
}
void Audio::sample(const char* data,int bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!decoder_ || bytes<=0) return;
    const int samples=opus_multistream_decode_float(decoder_,reinterpret_cast<const unsigned char*>(data),bytes,pcm_.data(),5760,0);
    if (samples<0) return; // one invalid Opus packet is recoverable
    if (!enabled_ || !device_) return;
    if (SDL_GetAudioDeviceStatus(device_)==SDL_AUDIO_STOPPED) {recovering_=true; return;}
    // No blocking sleep on the receive path and no unbounded output queue.
    const auto count=Uint32(samples*config_.channelCount*sizeof(float));
    const auto cap=Uint32(config_.sampleRate*config_.channelCount*sizeof(float)/20);
    if (SDL_GetQueuedAudioSize(device_)+count>cap) return;
    if (SDL_QueueAudio(device_,pcm_.data(),count)!=0) recovering_=true;
    else ++queuedFrames_;
}
bool Audio::setEnabled(bool value) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_=value;
    if (!value) {if(device_) {SDL_ClearQueuedAudio(device_); SDL_PauseAudioDevice(device_,1);} return true;}
    if(device_) SDL_PauseAudioDevice(device_,0);
    return !decoder_ || openDevice();
}
void Audio::deviceRemoved(SDL_AudioDeviceID id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(id!=device_) return;
    SDL_CloseAudioDevice(device_); device_=0; recovering_=true; lastAttempt_=0;
}
void Audio::maintain() {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!decoder_ || !enabled_ || (!recovering_ && device_) || monotonicMs()-lastAttempt_<1000) return;
    lastAttempt_=monotonicMs();
    if(device_) {SDL_ClearQueuedAudio(device_); SDL_CloseAudioDevice(device_); device_=0;}
    openDevice();
}
std::string Audio::state() {
    std::lock_guard<std::mutex> lock(mutex_);
    if(!enabled_) return "muted";
    if(device_ && !recovering_) return "playing";
    return decoder_?"recovering":"unavailable";
}
void Audio::cleanup() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_) {SDL_ClearQueuedAudio(device_); SDL_CloseAudioDevice(device_); device_=0;}
    if (decoder_) {opus_multistream_decoder_destroy(decoder_); decoder_=nullptr;}
    pcm_.clear();
}
}
