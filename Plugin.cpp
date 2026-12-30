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
    auto matches = [&](const PROPERTYKEY& key, const wchar_t* expected) {
      PROPVARIANT value{};
      const bool match = SUCCEEDED(store->GetValue(key, &value))
        && value.vt == VT_LPWSTR && value.pwszVal
        && _wcsicmp(value.pwszVal, expected) == 0;
      PropVariantClear(&value);
      return match;
    };
    // Windows can rename the endpoint without changing its driver description.
    if (matches(PKEY_Device_DeviceDesc, L"CABLE Input")
        && matches(PKEY_DeviceInterface_FriendlyName, L"VB-Audio Virtual Cable")) {
      *endpoint = device.Detach();
      return true;
    }
  }
  return false;
}
constexpr float muteDb = -90.f;

String levelText(float db) {
  if (db <= muteDb) return String::fromUTF8("-\xe2\x88\x9e dB");
  return (db > 0.f ? "+" : "") + String(db, 1) + " dB";
}

AudioParameterFloat* makeLevel(String id, int version, String name, float initial) {
  auto attributes = AudioParameterFloatAttributes()
    .withStringFromValueFunction([](float db, int) { return levelText(db); })
    .withValueFromStringFunction([](String value) {
      return value.contains(String::fromUTF8("\xe2\x88\x9e")) ? muteDb : value.getFloatValue();
    });
  return new AudioParameterFloat(ParameterID(id, version), name,
    NormalisableRange<float>(muteDb, 6.f, 0.1f, 3.f), initial, attributes);
}

struct Frame { float left, right; };
class ExitProcessor final : public AudioProcessor {
public:
  ExitProcessor() : AudioProcessor(BusesProperties()
    .withInput("In", AudioChannelSet::stereo(), true)
    .withOutput("Out", AudioChannelSet::stereo(), true)) {
    addParameter(volume = makeLevel("cableVolume", 3, "CABLE Volume", 0.f));
    addParameter(bypass = new AudioParameterBool(ParameterID("bypass", 1), "Bypass", false));
    addParameter(dawVolume = makeLevel("dawVolume", 3, "DAW Volume", 0.f));
    addParameter(sync = new AudioParameterBool(ParameterID("sync", 3), "Sync to CABLE", false));
  }
  ~ExitProcessor() override { releaseResources(); }
  AudioParameterFloat* volume;
  AudioParameterFloat* dawVolume;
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
    dawGain.reset(rate, 0.01);
    cableGain.setCurrentAndTargetValue(Decibels::decibelsToGain(volume->get(), muteDb));
    dawGain.setCurrentAndTargetValue(sync->get() ? cableGain.getCurrentValue()
                                                   : Decibels::decibelsToGain(dawVolume->get(), muteDb));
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
    const float cableTarget = Decibels::decibelsToGain(volume->get(), muteDb);
    cableGain.setTargetValue(cableTarget);
    dawGain.setTargetValue(sync->get() ? cableTarget : Decibels::decibelsToGain(dawVolume->get(), muteDb));
    float peaks[6]{};
    for (unsigned i = 0; i < samples; ++i) {
      const float send = cableGain.getNextValue();
      const float monitor = dawGain.getNextValue();
      Frame frame{left[i] * send, right[i] * send};
      peaks[0] = jmax(peaks[0], std::abs(left[i]));
      peaks[1] = jmax(peaks[1], std::abs(right[i]));
      left[i] *= monitor;
      if (right != left) right[i] *= monitor;
      peaks[4] = jmax(peaks[4], std::abs(left[i]));
      peaks[5] = jmax(peaks[5], std::abs(right[i]));
      if (i < length) queue[(write + i) % capacity] = frame;
      peaks[2] = jmax(peaks[2], std::abs(frame.left));
      peaks[3] = jmax(peaks[3], std::abs(frame.right));
    }
    writeIndex = write + length;
    for (int channel = 0; channel < 6; ++channel) {
      float previous = meters[channel].load();
      while (previous < peaks[channel]
          && !meters[channel].compare_exchange_weak(previous, peaks[channel])) {}
    }
  }
  void processBlockBypassed(AudioBuffer<float>&, MidiBuffer&) override {}
  std::atomic<float> meters[6]{};
  void getStateInformation(MemoryBlock& data) override {
    MemoryOutputStream stream(data, false);
    stream.writeString("dB");
    stream.writeBool(bypass->get());
    stream.writeFloat(volume->get());
    stream.writeFloat(dawVolume->get());
    stream.writeBool(sync->get());
  }
  void setStateInformation(const void* data, int bytes) override {
    MemoryInputStream stream(data, size_t(bytes), false);
    if (stream.readString() != "dB" || stream.getNumBytesRemaining() < 10) {
      *bypass = false;
      *volume = 0.f;
      *dawVolume = 0.f;
      *sync = false;
      return;
    }
    *bypass = stream.readBool();
    *volume = stream.readFloat();
    *dawVolume = stream.readFloat();
    *sync = stream.readBool();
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
  SmoothedValue<float> cableGain, dawGain;
  AudioParameterBool* bypass;

  std::atomic<unsigned> readIndex{0}, writeIndex{0};
  static constexpr unsigned capacity = 65536;
  Frame queue[capacity];
  std::atomic<bool> running{false};
  std::thread worker;
};


class ConsoleSkin final : public LookAndFeel_V4 {
public:
  void drawLinearSlider(Graphics& g, int x, int y, int width, int height,
                        float pos, float, float, Slider::SliderStyle, Slider& slider) override {
    const int centre = x + width / 2;
    g.setColour(Colour(0xff0b0d0e));
    g.fillRect(centre - 4, y, 8, height);
    g.setColour(Colour(0xff62676a));
    g.fillRect(centre + 4, y, 1, height);
    const int top = roundToInt(pos) - 16;
    g.setColour(Colour(0xff111315));
    g.fillRect(centre - 19, top - 1, 38, 36);
    ColourGradient metal(Colour(0xffe3e6e8), 0.f, float(top),
                         Colour(0xff777e84), 0.f, float(top + 32), false);
    metal.addColour(0.46, Colour(0xff959ca1));
    metal.addColour(0.54, Colour(0xffdedfe0));
    g.setGradientFill(metal);
    g.fillRect(centre - 17, top, 34, 32);
    g.setColour(Colour(0xff17191b));
    g.fillRect(centre - 17, top + 14, 34, 5);
    g.setColour(slider.findColour(Slider::trackColourId));
    g.fillRect(centre - 17, top + 15, 34, 2);
  }
};

class Panel final : public AudioProcessorEditor, private Timer {
public:
  Panel(ExitProcessor& processor) : AudioProcessorEditor(processor), owner(processor) {
    for (auto& meter : owner.meters) meter.store(0.f);
    setSize(424, 462);
    auto setup = [this](Slider& fader, int x, Colour tint) {
      addAndMakeVisible(fader);
      fader.setLookAndFeel(&skin);
      fader.setSliderStyle(Slider::LinearVertical);
      fader.setTextBoxStyle(Slider::TextBoxBelow, false, 84, 26);
      fader.setColour(Slider::textBoxBackgroundColourId, Colour(0xff111416));
      fader.setColour(Slider::textBoxOutlineColourId, Colour(0xff50575c));
      fader.setColour(Slider::textBoxTextColourId, tint);
      fader.setBounds(x - 42, 48, 84, 344);
      fader.setColour(Slider::trackColourId, tint);
    };
    setup(cable, 132, Colour(0xff6eceff));
    setup(daw, 302, Colour(0xff75e0b3));
    cableAttachment = std::make_unique<SliderParameterAttachment>(*owner.volume, cable);
    dawAttachment = std::make_unique<SliderParameterAttachment>(*owner.dawVolume, daw);
    addAndMakeVisible(link);
    link.setBounds(143, 413, 150, 32);
    linkAttachment = std::make_unique<ButtonParameterAttachment>(*owner.sync, link);
    updateLink();
    startTimerHz(30);
  }
  void updateLink() {
    bool linked = owner.sync->get();
    daw.setEnabled(!linked);
    if (linked)
      daw.setValue(owner.volume->get(), dontSendNotification);
    else if (wasLinked)
      daw.setValue(owner.dawVolume->get(), dontSendNotification);
    wasLinked = linked;
  }
  void timerCallback() override {
    updateLink();
    for (int i = 0; i < 6; ++i)
      levels[i] = jmax(owner.meters[i].exchange(0.f), levels[i] * 0.90f);
    repaint();
  }
  void paint(Graphics& g) override {
    g.fillAll(Colour(0xff292d30));
    g.setColour(Colour(0xff181b1d));
    g.fillRect(0, 405, getWidth(), 57);
    constexpr int centres[] = {36, 200, 370};
    g.setFont(15.f);
    for (int i = 0; i < 3; ++i) {
      g.setColour(Colour(0xff181b1d));
      g.fillRect(centres[i] - 20, 48, 40, 314);
      g.setColour(Colours::white);
      g.drawText(i == 0 ? "IN" : "OUT", centres[i] - 24, 13, 48, 28, Justification::centred);
    }
    for (int x : {82, 252}) {
      g.setColour(Colour(0xff141619));
      g.fillRect(x, 0, 2, 405);
    }
    g.setColour(Colour(0xff6eceff));
    g.drawText("CABLE", 90, 13, 84, 28, Justification::centred);
    g.setColour(Colour(0xff75e0b3));
    g.drawText("DAW", 260, 13, 84, 28, Justification::centred);
    g.setFont(12.f);
    for (int db : {6, 0, -6, -12, -18, -24, -36, -48, -60}) {
      int y = cable.getY() + roundToInt(cable.getPositionOfValue(db));
      g.setColour(db == 0 ? Colours::white : Colour(0xffb7bdc1));
      g.drawText(db == 6 ? "+6" : String(db), 56, y - 8, 26, 16, Justification::centred);
      for (int x : {132, 302}) {
        g.fillRect(x - 33, y, 11, 1);
        g.fillRect(x + 22, y, 11, 1);
      }
    }
    for (int i = 0; i < 6; ++i) {
      int x = centres[i / 2] - 15 + (i % 2) * 16;
      float peak = Decibels::gainToDecibels(levels[i], muteDb);
      g.setColour(Colour(0xff080b0c));
      g.fillRect(x, 58, 14, 294);
      for (int y = 58; y < 352; y += 4) {
        float db = float(cable.proportionOfLengthToValue(
          jlimit(0., 1., (352. - y) / 294.)));
        if (db > peak || peak <= muteDb) continue;
        g.setColour(db > 0 ? Colour(0xffff6259) : db >= -6 ? Colour(0xffffc457)
                                                           : Colour(0xff50d591));
        g.fillRect(x, y, 14, 3);
      }
      g.setColour(Colour(0xffcbd1d4));
      g.drawText(i % 2 ? "R" : "L", x, 366, 14, 30, Justification::centred);
    }
  }
private:
  ExitProcessor& owner;
  ConsoleSkin skin;
  float levels[6]{};
  Slider cable, daw;
  ToggleButton link{"Sync to CABLE"};
  bool wasLinked = false;
  std::unique_ptr<SliderParameterAttachment> cableAttachment, dawAttachment;
  std::unique_ptr<ButtonParameterAttachment> linkAttachment;
};

AudioProcessorEditor* ExitProcessor::createEditor() { return new Panel(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ExitProcessor(); }
