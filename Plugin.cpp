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

struct Device {
  String id, name;
};

Device describe(IMMDevice* device) {
  LPWSTR id = nullptr;
  ComPtr<IPropertyStore> store;
  PROPVARIANT value{};
  Device info;
  if (SUCCEEDED(device->GetId(&id))) {
    info.id = id;
    CoTaskMemFree(id);
  }
  if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store))
      && SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &value))
      && value.vt == VT_LPWSTR)
    info.name = value.pwszVal;
  PropVariantClear(&value);
  return info;
}

struct Frame { float left, right; };
class ExitProcessor final : public AudioProcessor {
public:
  ExitProcessor() : AudioProcessor(BusesProperties()
    .withInput("In", AudioChannelSet::stereo(), true)
    .withOutput("Out", AudioChannelSet::stereo(), true)) {
    addParameter(volume = new AudioParameterFloat(ParameterID("volume", 1), "Volume",
      NormalisableRange<float>(0.f, 100.f, 0.1f), 100.f));
    addParameter(bypass = new AudioParameterBool(ParameterID("bypass", 1), "Bypass", false));
  }
  ~ExitProcessor() override { releaseResources(); }
  AudioParameterFloat* volume;
  AudioProcessorParameter* getBypassParameter() const override { return bypass; }
  bool isBusesLayoutSupported(const BusesLayout& layout) const override {
    auto input = layout.getMainInputChannelSet();
    return input == layout.getMainOutputChannelSet()
      && (input == AudioChannelSet::mono() || input == AudioChannelSet::stereo());
  }
  void prepareToPlay(double rate, int) override {
    releaseResources();
    readIndex = writeIndex = 0;
    gain.reset(rate, 0.01);
    gain.setCurrentAndTargetValue(volume->get() / 100.f);
    running = true;
    worker = std::thread([this, rate] {
      Apartment apartment;
      while (running) {
        auto version = revision.load();
        connected = false;
        render((int)rate, version);
        connected = false;
        for (int i = 0; running && version == revision && i < 50; ++i)
          Sleep(10);
      }
    });
  }
  void releaseResources() override {
    running = false;
    if (worker.joinable()) worker.join();
  }
  void render(int rate, unsigned version) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> endpoint;
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> sink;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&devices)))) return;
    auto id = selection();
    auto resolve = [&](IMMDevice** target) {
      return id.isEmpty() ? devices->GetDefaultAudioEndpoint(eRender, eMultimedia, target)
                          : devices->GetDevice(id.toWideCharPointer(), target);
    };
    if (FAILED(resolve(&endpoint))) return;
    auto active = describe(endpoint.Get()).id;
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
    int poll = 0;
    while (running && version == revision) {
      if (id.isEmpty() && ++poll >= 250) {
        poll = 0;
        ComPtr<IMMDevice> current;
        if (FAILED(resolve(&current)) || describe(current.Get()).id != active) break;
      }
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
    if (connected && buffer.getNumChannels() && !isNonRealtime()) {
      auto left = buffer.getReadPointer(0);
      auto right = buffer.getReadPointer(buffer.getNumChannels() - 1);
      unsigned write = writeIndex.load();
      unsigned length = jmin(unsigned(buffer.getNumSamples()), capacity - (write - readIndex.load()));
      gain.setTargetValue(volume->get() / 100.f);
      for (unsigned i = 0; i < length; ++i) {
        float level = gain.getNextValue();
        queue[(write + i) % capacity] = {left[i] * level, right[i] * level};
      }
      writeIndex = write + length;
    }
    buffer.clear();
  }
  void processBlockBypassed(AudioBuffer<float>&, MidiBuffer&) override {}
  String selection() {
    const ScopedLock lock(mutex);
    return selected;
  }
  void select(String id) {
    const ScopedLock lock(mutex);
    if (id != selected) {
      selected = id;
      ++revision;
    }
  }
  void getStateInformation(MemoryBlock& data) override {
    MemoryOutputStream stream(data, false);
    stream.writeString(selection());
    stream.writeBool(bypass->get());
    stream.writeFloat(volume->get());
  }
  void setStateInformation(const void* data, int bytes) override {
    MemoryInputStream stream(data, size_t(bytes), false);
    select(stream.readString());
    *bypass = stream.readBool();
    *volume = stream.getNumBytesRemaining() >= 4 ? stream.readFloat() : 100.f;
  }
  bool hasEditor() const override { return true; }
  AudioProcessorEditor* createEditor() override;
  const String getName() const override { return "TrackExit"; }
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
  SmoothedValue<float> gain;
  AudioParameterBool* bypass;
  CriticalSection mutex;
  String selected;
  std::atomic<unsigned> revision{0}, readIndex{0}, writeIndex{0};
  static constexpr unsigned capacity = 65536;
  Frame queue[capacity];
  std::atomic<bool> running{false};
  std::thread worker;
};

class Panel final : public AudioProcessorEditor, private Timer {
public:
  Panel(ExitProcessor& processor) : AudioProcessorEditor(processor), owner(processor) {
    setSize(440, 196);
    addAndMakeVisible(slider);
    slider.setBounds(90, 104, 330, 36);
    slider.setTextValueSuffix(" %");
    attachment = std::make_unique<SliderParameterAttachment>(*owner.volume, slider);
    addAndMakeVisible(menu);
    menu.setBounds(20, 58, 400, 36);
    menu.onChange = [this] {
      int index = menu.getSelectedItemIndex();
      if (index >= 0) owner.select(ids[index]);
    };
    timerCallback();
    startTimer(1200);
  }
  void timerCallback() override {
    repaint();
    if (menu.isPopupActive()) return;
    Apartment apartment;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDeviceCollection> list;
    StringArray names{"Windows Default"}, keys{String()};
    UINT count = 0;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                   IID_PPV_ARGS(&devices)))
        && SUCCEEDED(devices->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)))
      list->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
      ComPtr<IMMDevice> device;
      if (FAILED(list->Item(i, &device))) continue;
      auto info = describe(device.Get());
      keys.add(info.id);
      names.add(info.name);
    }
    auto current = owner.selection();
    if (!keys.contains(current)) {
      keys.add(current);
      names.add("Device unavailable");
    }
    if (keys != ids || names != labels) {
      ids = keys;
      labels = names;
      menu.clear(dontSendNotification);
      menu.addItemList(labels, 1);
    }
    menu.setSelectedItemIndex(ids.indexOf(current), dontSendNotification);
  }
  void paint(Graphics& g) override {
    g.fillAll(Colour(0xff14202b));
    g.setColour(Colours::white);
    g.setFont(22.f);
    g.drawText("TrackExit", 20, 14, 200, 30, Justification::centredLeft);
    g.setFont(14.f);
    g.setColour(Colour(0xff68dfc5));
    g.drawText("WASAPI  /  SHARED", 220, 14, 200, 30, Justification::centredRight);
    g.drawText("Volume", 20, 104, 70, 36, Justification::centredLeft);
    g.drawText(owner.getBypassParameter()->getValue() > 0.5f ? "Bypass  /  Cubase"
      : owner.connected ? "Output connected" : "Waiting for output", 20, 148, 400, 30,
      Justification::centredLeft);
  }
private:
  ExitProcessor& owner;
  Slider slider;
  std::unique_ptr<SliderParameterAttachment> attachment;
  ComboBox menu;
  StringArray ids, labels;
};
AudioProcessorEditor* ExitProcessor::createEditor() { return new Panel(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new ExitProcessor(); }


