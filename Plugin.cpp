#include <juce_audio_processors/juce_audio_processors.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <thread>
using namespace juce;
using Microsoft::WRL::ComPtr;

struct Apartment {
  HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ~Apartment() {
    if (SUCCEEDED(result)) CoUninitialize();
  }
};

bool findCable(IMMDeviceEnumerator* devices, IMMDevice** endpoint) {
  ComPtr<IMMDeviceCollection> list;
  UINT count = 0;
  if (FAILED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list))
      || FAILED(list->GetCount(&count))) return false;
  for (UINT i = 0; i < count; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IPropertyStore> store;
    if (FAILED(list->Item(i, &device))
        || FAILED(device->OpenPropertyStore(STGM_READ, &store))) continue;
    PROPVARIANT value{};
    String name;
    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
      name = value.pwszVal;
    PropVariantClear(&value);
    if (name.endsWithIgnoreCase("(VB-Audio Virtual Cable)")
        && !name.containsIgnoreCase("16ch")) {
      *endpoint = device.Detach();
      return true;
    }
  }
  return false;
}
struct Frame { float left, right; };
class ExitProcessor final : public AudioProcessor {
public:
  ExitProcessor() : AudioProcessor(BusesProperties()
    .withInput("In", AudioChannelSet::stereo(), true)
    .withOutput("Out", AudioChannelSet::stereo(), true)) {
    addParameter(volume = new AudioParameterFloat(ParameterID("volume", 1), "CABLE Volume",
      NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f));
    addParameter(bypass = new AudioParameterBool(ParameterID("bypass", 1), "Bypass", false));
    addParameter(cubaseVolume = new AudioParameterFloat(ParameterID("cubaseVolume", 2), "Cubase Volume",
      NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f));
    addParameter(sync = new AudioParameterBool(ParameterID("sync", 2), "Sync to CABLE", true));
  }
  ~ExitProcessor() override { releaseResources(); }
  AudioParameterFloat* volume;
  AudioParameterFloat* cubaseVolume;
  AudioParameterBool* sync;
  AudioProcessorParameter* getBypassParameter() const override { return bypass; }
  bool isBusesLayoutSupported(const BusesLayout& layout) const override {
    auto input = layout.getMainInputChannelSet();
    return input == layout.getMainOutputChannelSet()
      && (input == AudioChannelSet::mono() || input == AudioChannelSet::stereo());
  }
  void prepareToPlay(double rate, int) override {
    releaseResources();
    readIndex = writeIndex = 0;
    cableGain.reset(rate, 0.01);
    cubaseGain.reset(rate, 0.01);
    cableGain.setCurrentAndTargetValue(volume->get() / 100.f);
    cubaseGain.setCurrentAndTargetValue(sync->get() ? cableGain.getCurrentValue()
                                                   : cubaseVolume->get() / 100.f);
    running = true;
    worker = std::thread([this, rate] {
      Apartment apartment;
      while (running) {
        render((int)rate);
        connected = false;
        for (int i = 0; running && i < 50; ++i)
          Sleep(10);
      }
    });
  }
  void releaseResources() override {
    running = false;
    if (worker.joinable()) worker.join();
  }
  void render(int rate) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> sink;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&devices)))) return;
    if (!findCable(devices.Get(), &endpoint)) return;
    if (FAILED(endpoint->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(client.GetAddressOf())))) return;
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, DWORD(rate), DWORD(rate * 8), 8, 32, 0};
    UINT32 size = 0;
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        300000, 0, &format, nullptr))
        || FAILED(client->GetBufferSize(&size))
        || FAILED(client->GetService(IID_PPV_ARGS(&sink)))) return;
    readIndex = writeIndex.load();
    if (FAILED(client->Start())) return;
    connected = true;
    while (running) {
      UINT32 pending = 0;
      if (FAILED(client->GetCurrentPadding(&pending))) break;
      unsigned read = readIndex.load();
      unsigned count = writeIndex.load() - read;
      if (count > unsigned(rate / 10)) {
        read += count - rate / 25;
        count = rate / 25;
      }
      unsigned frames = jmin(count, size - pending);
      if (frames) {
        BYTE* bytes = nullptr;
        if (FAILED(sink->GetBuffer(frames, &bytes))) break;
        auto output = reinterpret_cast<Frame*>(bytes);
        for (unsigned i = 0; i < frames; ++i)
          output[i] = queue[(read + i) % capacity];
        readIndex = read + frames;
        if (FAILED(sink->ReleaseBuffer(frames, 0))) break;
      }
      Sleep(2);
    }
    client->Stop();
  }
  void processBlock(AudioBuffer<float>& buffer, MidiBuffer&) override {
    if (bypass->get()) return;
    if (!buffer.getNumChannels()) return;
    auto left = buffer.getWritePointer(0);
    auto right = buffer.getWritePointer(buffer.getNumChannels() - 1);
    unsigned write = writeIndex.load();
    unsigned samples = unsigned(buffer.getNumSamples());
    unsigned length = connected && !isNonRealtime()
      ? jmin(samples, capacity - (write - readIndex.load())) : 0;
    const float cableTarget = volume->get() / 100.f;
    cableGain.setTargetValue(cableTarget);
    cubaseGain.setTargetValue(sync->get() ? cableTarget : cubaseVolume->get() / 100.f);
    float peaks[2]{};
    for (unsigned i = 0; i < samples; ++i) {
      const float send = cableGain.getNextValue();
      const float monitor = cubaseGain.getNextValue();
      Frame frame{left[i] * send, right[i] * send};
      left[i] *= monitor;
      if (right != left) right[i] *= monitor;
      if (i < length) queue[(write + i) % capacity] = frame;
      peaks[0] = jmax(peaks[0], std::abs(frame.left));
      peaks[1] = jmax(peaks[1], std::abs(frame.right));
    }
    writeIndex = write + length;
    for (int channel = 0; channel < 2; ++channel) {
      float previous = meters[channel].load();
      while (previous < peaks[channel]
          && !meters[channel].compare_exchange_weak(previous, peaks[channel])) {}
    }
  }
  void processBlockBypassed(AudioBuffer<float>&, MidiBuffer&) override {}
  std::atomic<float> meters[2]{{0.f}, {0.f}};
  void getStateInformation(MemoryBlock& data) override {
    MemoryOutputStream stream(data, false);
    stream.writeString(String());
    stream.writeBool(bypass->get());
    stream.writeFloat(volume->get());
    stream.writeFloat(cubaseVolume->get());
    stream.writeBool(sync->get());
  }
  void setStateInformation(const void* data, int bytes) override {
    MemoryInputStream stream(data, size_t(bytes), false);
    stream.readString(); // Skip the legacy device ID.
    *bypass = stream.readBool();
    *volume = stream.getNumBytesRemaining() >= 4 ? stream.readFloat() : 100.f;
    *cubaseVolume = stream.getNumBytesRemaining() >= 4 ? stream.readFloat() : volume->get();
    *sync = stream.isExhausted() || stream.readBool();
  }
  bool hasEditor() const override { return true; }
  AudioProcessorEditor* createEditor() override;
  const String getName() const override { return JucePlugin_Name; }
  bool acceptsMidi() const override { return false; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 0; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const String getProgramName(int) override { return {}; }
  void changeProgramName(int, const String&) override {}
  std::atomic<bool> connected{false};
private:
  SmoothedValue<float> cableGain, cubaseGain;
  AudioParameterBool* bypass;

  std::atomic<unsigned> readIndex{0}, writeIndex{0};
  static constexpr unsigned capacity = 65536;
  Frame queue[capacity];
  std::atomic<bool> running{false};
  std::thread worker;
};

class Panel final : public AudioProcessorEditor, private Timer {
public:
  Panel(ExitProcessor& processor) : AudioProcessorEditor(processor), owner(processor) {
    setSize(380, 212);
    auto setup = [this](Slider& slider, int y, Colour colour) {
      addAndMakeVisible(slider);
      slider.setBounds(83, y, 283, 32);
      slider.setTextValueSuffix(" %");
      slider.setNumDecimalPlacesToDisplay(1);
      slider.setColour(Slider::trackColourId, colour);
      slider.setColour(Slider::thumbColourId, Colours::white);
      slider.setColour(Slider::textBoxOutlineColourId, Colours::transparentBlack);
    };
    setup(cable, 14, Colour(0xff75bfea));
    setup(cubase, 132, Colour(0xff52d5a6));
    cableAttachment = std::make_unique<SliderParameterAttachment>(*owner.volume, cable);
    cubaseAttachment = std::make_unique<SliderParameterAttachment>(*owner.cubaseVolume, cubase);
    addAndMakeVisible(link);
    link.setBounds(88, 170, 240, 28);
    linkAttachment = std::make_unique<ButtonParameterAttachment>(*owner.sync, link);
    updateLink();
    startTimerHz(30);
  }
  void updateLink() {
    bool linked = owner.sync->get();
    cubase.setEnabled(!linked);
    if (linked)
      cubase.setValue(owner.volume->get(), dontSendNotification);
    else if (wasLinked)
      cubase.setValue(owner.cubaseVolume->get(), dontSendNotification);
    wasLinked = linked;
  }
  void timerCallback() override {
    updateLink();
    for (int channel = 0; channel < 2; ++channel)
      levels[channel] = jmax(owner.meters[channel].exchange(0.f), levels[channel] * 0.90f);
    repaint(0, 48, getWidth(), 84);
  }
  void paint(Graphics& g) override {
    g.fillAll(Colour(0xff25292f));
    g.setColour(Colours::white);
    g.setFont(15.f);
    g.drawText("CABLE", 16, 14, 67, 32, Justification::centredLeft);
    g.drawText("Cubase", 16, 132, 67, 32, Justification::centredLeft);
    auto position = [](float db) { return 38 + roundToInt((db + 60.f) * 5.3f); };
    g.setFont(12.f);
    for (int db : {-60, -48, -36, -24, -12, -6, 0}) {
      g.setColour(Colour(0xffb6bec8));
      g.drawText(String(db), position(float(db)) - 14, 94, 28, 22, Justification::centred);
    }
    for (int channel = 0; channel < 2; ++channel) {
      int y = 56 + 20 * channel;
      g.setColour(Colours::white);
      g.drawText(channel ? "R" : "L", 16, y, 20, 15, Justification::centredLeft);
      g.setColour(Colour(0xff101318));
      g.fillRect(38, y, 318, 15);
      float peak = Decibels::gainToDecibels(levels[channel], -60.f);
      for (int db = -60; db < peak && db < 0; ++db) {
        g.setColour(db >= -1 ? Colour(0xffff675c) : db >= -6 ? Colour(0xffffc660)
                                                         : Colour(0xff52d5a6));
        g.fillRect(position(float(db)), y, 4, 15);
      }
    }
  }
private:
  ExitProcessor& owner;
  float levels[2]{};
  Slider cable, cubase;
  ToggleButton link{"Sync to CABLE"};
  bool wasLinked = false;
  std::unique_ptr<SliderParameterAttachment> cableAttachment, cubaseAttachment;
  std::unique_ptr<ButtonParameterAttachment> linkAttachment;
};
AudioProcessorEditor* ExitProcessor::createEditor() { return new Panel(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ExitProcessor(); }
