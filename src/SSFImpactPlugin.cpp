// SSF Impact plugin for Visual Pinball X 10.9
//
// Brings back the "SSF Impactor" effect of the legacy DirectOutput Framework, which libDOF
// (the DOF engine of VPX 10.9) does not implement: a short punchy impact sound is played on
// the cabinet exciters each time a flipper, slingshot, bumper or knocker fires, and a low
// rumble emulates a shaker motor / gear motor.
//
// Triggers:
//  - DOF events (PinMAME solenoids/switches/lamps/GI, B2S 'E' events from table scripts),
//    mapped through a DOF config tool ini file (default: directoutputconfig2.ini, the SSF
//    LedWiz equivalent device), using the column layout given in ssfimpact.ini.
//  - Flipper buttons (VPX input actions), for tables whose DOF config has no flipper triggers.
//
// Sound is rendered on its own WASAPI shared mode stream, so it is mixed by Windows with the
// table sound and goes through the same Equalizer APO chain (Peace, ThumpSSF, PinVolSSF...).
//
// Settings:
//  - Feel settings (levels, front/rear balance, shaker and thump feel) are VPX plugin settings:
//    adjustable live in the in-game menu (F12 > Plugin Settings > SSF Impact), saved by VPX.
//  - Setup settings (output device, channels, DOF config file, column layout) are read from
//    ssfimpact.ini, next to the plugin dll, at each game start.

#include "plugins/VPXPlugin.h"
#include "plugins/B2SPluginEventStream.h"
#include "plugins/ControllerPlugin.h"
#include "plugins/LoggingPlugin.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <ksmedia.h>
#include <avrt.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace std::string_literals;

namespace SSFImpact {

static const MsgPluginAPI* msgApi = nullptr;
static VPXPluginAPI* vpxApi = nullptr;
static uint32_t endpointId = 0;
static unsigned int onGameStartId = 0;
static unsigned int onGameEndId = 0;
static unsigned int onActionChangedId = 0;
static bool gameRunning = false;

static constexpr float PI = 3.14159265358979f;

LPI_USE_CPP();
#define LOGI SSFImpact::LPI_LOGI_CPP
#define LOGW SSFImpact::LPI_LOGW_CPP
#define LOGE SSFImpact::LPI_LOGE_CPP
LPI_IMPLEMENT_CPP

///////////////////////////////////////////////////////////////////////////////
// Live settings (in-game menu: F12 > Plugin Settings > SSF Impact)
// Registration order is the display order. Defaults are the values tuned on this cabinet.

// Levels
MSGPI_FLOAT_VAL_SETTING(masterProp, "ImpactLevel", "Master level", "Overall strength of all thumps", true, 0.f, 2.f, 0.05f, 0.6f);
MSGPI_FLOAT_VAL_SETTING(flipperProp, "FlipperLevel", "Flipper level", "Strength of flipper thumps", true, 0.f, 2.f, 0.05f, 0.6f);
MSGPI_FLOAT_VAL_SETTING(slingProp, "SlingLevel", "Slingshot level", "Strength of slingshot thumps", true, 0.f, 2.f, 0.05f, 1.0f);
MSGPI_FLOAT_VAL_SETTING(bumperProp, "BumperLevel", "Bumper level", "Strength of pop bumper / kicker thumps", true, 0.f, 2.f, 0.05f, 0.8f);
MSGPI_FLOAT_VAL_SETTING(knockerProp, "KnockerLevel", "Knocker level", "Strength of the knocker thump", true, 0.f, 2.f, 0.05f, 1.0f);
MSGPI_FLOAT_VAL_SETTING(shakerProp, "ShakerLevel", "Shaker level", "Strength of the shaker motor rumble", true, 0.f, 2.f, 0.05f, 0.6f);
MSGPI_FLOAT_VAL_SETTING(gearProp, "GearLevel", "Gear motor level", "Strength of the gear motor sound", true, 0.f, 2.f, 0.05f, 0.45f);
// Balance
MSGPI_FLOAT_VAL_SETTING(balanceProp, "Balance", "Front / rear balance", "-1 = front exciters only, 0 = both equally, +1 = rear exciters only", true, -1.f, 1.f, 0.05f, 0.f);
MSGPI_FLOAT_VAL_SETTING(subProp, "SubLevel", "Bass shaker direct", "Extra direct send of all effects to the bass shaker (SUB channel), on top of the Equalizer APO feed", true, 0.f, 1.f, 0.05f, 0.f);
// Shaker feel
MSGPI_FLOAT_VAL_SETTING(shakerFreqProp, "ShakerFreq", "Shaker pitch (Hz)", "Frequency of the shaker rumble. Lower is deeper, higher is buzzier", true, 20.f, 80.f, 1.f, 35.f);
MSGPI_FLOAT_VAL_SETTING(shakerPulseProp, "ShakerPulse", "Shaker pulse (Hz)", "Speed of the motor-like throb in the rumble. 0 = steady rumble", true, 0.f, 15.f, 0.5f, 7.f);
MSGPI_FLOAT_VAL_SETTING(shakerLengthProp, "ShakerLength", "Shaker length", "Multiplier on how long each rumble lasts", true, 0.25f, 3.f, 0.05f, 1.f);
// Thump feel
MSGPI_FLOAT_VAL_SETTING(thumpLengthProp, "ThumpLength", "Thump length", "1 = full thump, lower = shorter and punchier", true, 0.2f, 1.f, 0.05f, 1.f);
MSGPI_FLOAT_VAL_SETTING(lowCutProp, "LowCut", "Thump low cut (Hz)", "Removes the deepest bass from thumps (raise it if thumps nudge the ball). 0 = off", true, 0.f, 120.f, 5.f, 0.f);
// Behavior
MSGPI_BOOL_VAL_SETTING(flipperButtonsProp, "FlipperButtons", "Flipper button thumps", "Thump on flipper button presses for tables without flipper triggers in the DOF config", true, true);
MSGPI_BOOL_VAL_SETTING(logEventsProp, "LogEvents", "Log events", "Write every effect fired to vpinball.log (troubleshooting)", true, false);

static MsgSettingDef* const allProps[] = { &masterProp, &flipperProp, &slingProp, &bumperProp, &knockerProp, &shakerProp, &gearProp,
   &balanceProp, &subProp, &shakerFreqProp, &shakerPulseProp, &shakerLengthProp, &thumpLengthProp, &lowCutProp, &flipperButtonsProp, &logEventsProp };

///////////////////////////////////////////////////////////////////////////////
// Small string helpers

static std::string Trim(const std::string& s)
{
   size_t a = 0, b = s.size();
   while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
   while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
   return s.substr(a, b - a);
}

static std::string Lower(std::string s)
{
   std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
   return s;
}

static std::vector<std::string> Split(const std::string& s, char sep)
{
   std::vector<std::string> out;
   std::string cur;
   for (char c : s)
   {
      if (c == sep) { out.push_back(cur); cur.clear(); }
      else cur += c;
   }
   out.push_back(cur);
   return out;
}

static std::filesystem::path PluginFolder()
{
   HMODULE hm = nullptr;
   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&PluginFolder), &hm);
   wchar_t buf[MAX_PATH * 4] = {};
   GetModuleFileNameW(hm, buf, static_cast<DWORD>(std::size(buf)));
   return std::filesystem::path(buf).parent_path();
}

///////////////////////////////////////////////////////////////////////////////
// Setup settings (ssfimpact.ini next to the dll)

enum class Port
{
   None, Flipper, Slingshot, Bumper, Knocker, Shaker, Gear
};

struct Settings
{
   std::string device;                                   // substring of the output device name, empty = Windows default output
   std::vector<std::string> frontChannels { "RL", "RR" }; // front exciters
   std::vector<std::string> rearChannels { "SL", "SR" };  // rear exciters
   int minIntervalMs = 40;                               // minimum delay between two impacts of the same port
   std::string dofConfig;                                // DOF config tool ini to read triggers from
   std::map<int, Port> columns;                          // DOF config column -> port
};

static Settings settings;

static Port ParsePort(const std::string& name)
{
   const std::string n = Lower(Trim(name));
   if (n.starts_with("flipper")) return Port::Flipper;
   if (n.starts_with("sling")) return Port::Slingshot;
   if (n.starts_with("bumper")) return Port::Bumper;
   if (n.starts_with("knocker") || n == "bell") return Port::Knocker;
   if (n.starts_with("shaker") || n.starts_with("hellball")) return Port::Shaker;
   if (n.starts_with("gear")) return Port::Gear;
   return Port::None;
}

static const char* PortName(Port p)
{
   switch (p)
   {
   case Port::Flipper: return "Flipper";
   case Port::Slingshot: return "Slingshot";
   case Port::Bumper: return "Bumper";
   case Port::Knocker: return "Knocker";
   case Port::Shaker: return "Shaker";
   case Port::Gear: return "Gear";
   default: return "None";
   }
}

static std::vector<std::string> ParseChannelList(const std::string& val)
{
   std::vector<std::string> out;
   for (const std::string& c : Split(val, ','))
      if (!Trim(c).empty())
         out.push_back(Trim(c));
   return out;
}

static void LoadSettings()
{
   Settings s;
   // Default column layout of the SSF Impactor device (LedWiz 2) as configured on this cabinet
   s.columns = { { 1, Port::Flipper }, { 2, Port::Flipper }, { 3, Port::Slingshot }, { 4, Port::Slingshot },
      { 5, Port::Bumper }, { 6, Port::Bumper }, { 7, Port::Bumper }, { 8, Port::Bumper }, { 9, Port::Bumper }, { 10, Port::Bumper },
      { 11, Port::Shaker }, { 12, Port::Knocker }, { 13, Port::Gear } };
   s.dofConfig = "E:\\DOF\\Config\\directoutputconfig2.ini";

   const std::filesystem::path iniPath = PluginFolder() / "ssfimpact.ini";
   std::ifstream f(iniPath);
   if (!f)
   {
      LOGW("No settings file found at "s + iniPath.string() + ", using defaults");
      settings = s;
      return;
   }
   bool columnsCleared = false;
   std::string line, section;
   while (std::getline(f, line))
   {
      line = Trim(line);
      if (line.empty() || line[0] == ';' || line[0] == '#')
         continue;
      if (line[0] == '[')
      {
         section = Lower(Trim(line.substr(1, line.find(']') - 1)));
         continue;
      }
      const size_t eq = line.find('=');
      if (eq == std::string::npos)
         continue;
      const std::string key = Lower(Trim(line.substr(0, eq)));
      std::string val = Trim(line.substr(eq + 1));
      const size_t comment = val.find(" ;");
      if (comment != std::string::npos)
         val = Trim(val.substr(0, comment));
      if (section == "columns")
      {
         if (!columnsCleared) { s.columns.clear(); columnsCleared = true; }
         try { s.columns[std::stoi(key)] = ParsePort(val); } catch (...) { }
         continue;
      }
      if (key == "device") s.device = val;
      else if (key == "frontchannels") s.frontChannels = ParseChannelList(val);
      else if (key == "rearchannels") s.rearChannels = ParseChannelList(val);
      else if (key == "minintervalms") { try { s.minIntervalMs = std::stoi(val); } catch (...) { } }
      else if (key == "dofconfig") s.dofConfig = val;
   }
   settings = s;
   LOGI("Settings loaded from "s + iniPath.string());
}

static float PortLevel(Port p)
{
   switch (p)
   {
   case Port::Flipper: return flipperProp_Get();
   case Port::Slingshot: return slingProp_Get();
   case Port::Bumper: return bumperProp_Get();
   case Port::Knocker: return knockerProp_Get();
   case Port::Shaker: return shakerProp_Get();
   case Port::Gear: return gearProp_Get();
   default: return 0.f;
   }
}

///////////////////////////////////////////////////////////////////////////////
// Sounds

struct Sound
{
   std::vector<float> data; // mono, at device rate
};

static bool LoadWav(const std::filesystem::path& path, int targetRate, Sound& out)
{
   std::ifstream f(path, std::ios::binary);
   if (!f)
      return false;
   std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
   if (b.size() < 44 || memcmp(b.data(), "RIFF", 4) != 0 || memcmp(b.data() + 8, "WAVE", 4) != 0)
      return false;
   int channels = 1, rate = 44100, bits = 16, fmtTag = 1;
   const uint8_t* pcm = nullptr;
   size_t pcmSize = 0;
   size_t pos = 12;
   while (pos + 8 <= b.size())
   {
      const uint32_t size = *reinterpret_cast<const uint32_t*>(b.data() + pos + 4);
      if (memcmp(b.data() + pos, "fmt ", 4) == 0 && pos + 8 + 16 <= b.size())
      {
         fmtTag = *reinterpret_cast<const uint16_t*>(b.data() + pos + 8);
         channels = *reinterpret_cast<const uint16_t*>(b.data() + pos + 10);
         rate = static_cast<int>(*reinterpret_cast<const uint32_t*>(b.data() + pos + 12));
         bits = *reinterpret_cast<const uint16_t*>(b.data() + pos + 22);
      }
      else if (memcmp(b.data() + pos, "data", 4) == 0)
      {
         pcm = b.data() + pos + 8;
         pcmSize = std::min<size_t>(size, b.size() - pos - 8);
      }
      pos += 8 + size + (size & 1);
   }
   if (pcm == nullptr || fmtTag != 1 || bits != 16 || channels < 1)
      return false;
   const size_t frames = pcmSize / (2 * channels);
   if (frames == 0)
      return false;
   std::vector<float> mono(frames);
   const int16_t* s = reinterpret_cast<const int16_t*>(pcm);
   for (size_t i = 0; i < frames; i++)
   {
      float acc = 0.f;
      for (int c = 0; c < channels; c++)
         acc += s[i * channels + c] / 32768.f;
      mono[i] = acc / static_cast<float>(channels);
   }
   // Linear resampling to device rate
   const double ratio = static_cast<double>(rate) / targetRate;
   const size_t outFrames = static_cast<size_t>(frames / ratio);
   out.data.resize(outFrames);
   for (size_t i = 0; i < outFrames; i++)
   {
      const double src = i * ratio;
      const size_t i0 = static_cast<size_t>(src);
      const size_t i1 = std::min(i0 + 1, frames - 1);
      const float t = static_cast<float>(src - i0);
      out.data[i] = mono[i0] * (1.f - t) + mono[i1] * t;
   }
   return true;
}

///////////////////////////////////////////////////////////////////////////////
// 2nd order high pass filter (RBJ biquad), used for the thump low cut

struct HighPass
{
   float cutoff = -1.f;
   bool bypass = true;
   float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
   float x1 = 0, x2 = 0, y1 = 0, y2 = 0;

   void Update(float fc, float rate)
   {
      if (fc == cutoff)
         return;
      cutoff = fc;
      bypass = fc < 1.f;
      if (bypass)
         return;
      const float w0 = 2.f * PI * fc / rate;
      const float cw = std::cos(w0), alpha = std::sin(w0) / (2.f * 0.7071f);
      const float a0 = 1.f + alpha;
      b0 = (1.f + cw) * 0.5f / a0;
      b1 = -(1.f + cw) / a0;
      b2 = (1.f + cw) * 0.5f / a0;
      a1 = -2.f * cw / a0;
      a2 = (1.f - alpha) / a0;
   }

   float Process(float x)
   {
      if (bypass)
         return x;
      const float y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1; x1 = x;
      y2 = y1; y1 = y;
      return y;
   }
};

///////////////////////////////////////////////////////////////////////////////
// WASAPI audio engine

class AudioEngine
{
public:
   ~AudioEngine() { Stop(); }

   bool Start()
   {
      Stop();
      m_stop = false;
      m_ready = false;
      m_thread = std::thread(&AudioEngine::Run, this);
      for (int i = 0; i < 200 && !m_ready && !m_failed; i++)
         std::this_thread::sleep_for(std::chrono::milliseconds(10));
      return m_ready;
   }

   void Stop()
   {
      m_stop = true;
      if (m_thread.joinable())
         m_thread.join();
      m_failed = false;
      m_ready = false;
   }

   void Impact(float level)
   {
      if (!m_ready || level <= 0.f || m_impact.data.empty())
         return;
      std::lock_guard lock(m_mutex);
      Voice v;
      v.sound = &m_impact;
      v.gain = std::min(level, 4.f);
      // Thump length: play only the start of the sample, fading out over the last quarter
      const float len = std::clamp(thumpLengthProp_Get(), 0.05f, 1.f);
      v.end = std::max<size_t>(1, static_cast<size_t>(m_impact.data.size() * len));
      v.fadeStart = len >= 0.999f ? v.end : static_cast<size_t>(v.end * 0.75f);
      m_voices.push_back(v);
   }

   // Start a motor with an intensity (0..1, live scaled by its level setting); duration > 0 stops it automatically
   void Motor(Port port, float intensity, int durationMs)
   {
      if (!m_ready)
         return;
      std::lock_guard lock(m_mutex);
      MotorState& m = port == Port::Gear ? m_gear : m_shaker;
      m.intensity = std::max(0.f, intensity);
      m.offAt = durationMs > 0 ? GetTickCount64() + durationMs : 0;
   }

   void MotorOff(Port port)
   {
      std::lock_guard lock(m_mutex);
      MotorState& m = port == Port::Gear ? m_gear : m_shaker;
      m.intensity = 0.f;
      m.offAt = 0;
   }

   void AllOff()
   {
      std::lock_guard lock(m_mutex);
      m_voices.clear();
      m_shaker.intensity = 0.f;
      m_gear.intensity = 0.f;
   }

private:
   struct Voice
   {
      const Sound* sound = nullptr;
      size_t pos = 0;
      size_t end = 0;
      size_t fadeStart = 0;
      float gain = 1.f;
   };
   struct MotorState
   {
      float intensity = 0.f; // requested by the trigger (0..1)
      float level = 0.f;     // smoothed output level
      uint64_t offAt = 0;
      size_t pos = 0;        // sample position (gear)
   };
   enum Role { NONE = 0, FRONT = 1, REAR = 2, SUB = 3 };

   void Run()
   {
      HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      const bool comInit = SUCCEEDED(hr);
      IMMDeviceEnumerator* enumerator = nullptr;
      IMMDevice* device = nullptr;
      IAudioClient* client = nullptr;
      IAudioRenderClient* render = nullptr;
      HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      WAVEFORMATEX* mix = nullptr;
      HANDLE mmcss = nullptr;
      DWORD taskIndex = 0;

      auto fail = [&](const std::string& msg)
      {
         LOGE("Audio: "s + msg);
         m_failed = true;
      };

      do
      {
         hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator));
         if (FAILED(hr)) { fail("cannot create device enumerator"); break; }
         device = FindDevice(enumerator);
         if (device == nullptr) { fail("no output device"); break; }
         hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&client));
         if (FAILED(hr)) { fail("cannot activate audio client"); break; }
         hr = client->GetMixFormat(&mix);
         if (FAILED(hr)) { fail("cannot get mix format"); break; }
         bool isFloat = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
         DWORD mask = 0;
         if (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
         {
            const WAVEFORMATEXTENSIBLE* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix);
            isFloat = ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            mask = ext->dwChannelMask;
         }
         if (!isFloat || mix->wBitsPerSample != 32) { fail("unsupported mix format (not 32 bit float)"); break; }
         m_nChannels = mix->nChannels;
         m_rate = static_cast<int>(mix->nSamplesPerSec);
         SetupRouting(mask);

         hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 200000 /* 20ms */, 0, mix, nullptr);
         if (FAILED(hr)) { fail("cannot initialize stream"); break; }
         client->SetEventHandle(event);
         hr = client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render));
         if (FAILED(hr)) { fail("cannot get render client"); break; }
         UINT32 bufferFrames = 0;
         client->GetBufferSize(&bufferFrames);

         if (!LoadSounds()) { fail("cannot load impact sound (sounds\\impact.wav) from plugin folder"); break; }

         mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
         hr = client->Start();
         if (FAILED(hr)) { fail("cannot start stream"); break; }
         LOGI("Audio output started: "s + m_deviceName + ", " + std::to_string(m_rate) + " Hz, " + std::to_string(m_nChannels) + " channels, " + m_routingDesc);
         m_ready = true;

         while (!m_stop)
         {
            if (WaitForSingleObject(event, 200) != WAIT_OBJECT_0)
               continue;
            UINT32 padding = 0;
            if (FAILED(client->GetCurrentPadding(&padding)))
               break;
            const UINT32 frames = bufferFrames - padding;
            if (frames == 0)
               continue;
            BYTE* data = nullptr;
            if (FAILED(render->GetBuffer(frames, &data)))
               break;
            Mix(reinterpret_cast<float*>(data), frames);
            render->ReleaseBuffer(frames, 0);
         }
         client->Stop();
      } while (false);

      m_ready = false;
      if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
      if (mix) CoTaskMemFree(mix);
      if (render) render->Release();
      if (client) client->Release();
      if (device) device->Release();
      if (enumerator) enumerator->Release();
      if (event) CloseHandle(event);
      if (comInit) CoUninitialize();
   }

   IMMDevice* FindDevice(IMMDeviceEnumerator* enumerator)
   {
      IMMDevice* found = nullptr;
      if (!settings.device.empty())
      {
         IMMDeviceCollection* devices = nullptr;
         if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices)))
         {
            UINT count = 0;
            devices->GetCount(&count);
            for (UINT i = 0; i < count && found == nullptr; i++)
            {
               IMMDevice* d = nullptr;
               if (FAILED(devices->Item(i, &d)))
                  continue;
               if (Lower(DeviceName(d)).find(Lower(settings.device)) != std::string::npos)
                  found = d;
               else
                  d->Release();
            }
            devices->Release();
         }
         if (found == nullptr)
            LOGW("Output device '"s + settings.device + "' not found, using Windows default output");
      }
      if (found == nullptr)
         enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &found);
      if (found)
         m_deviceName = DeviceName(found);
      return found;
   }

   static std::string DeviceName(IMMDevice* d)
   {
      std::string result;
      IPropertyStore* props = nullptr;
      if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, &props)))
      {
         PROPVARIANT v;
         PropVariantInit(&v);
         if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR)
         {
            const int n = WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, nullptr, 0, nullptr, nullptr);
            result.resize(n > 0 ? n - 1 : 0);
            if (n > 1)
               WideCharToMultiByte(CP_UTF8, 0, v.pwszVal, -1, result.data(), n, nullptr, nullptr);
         }
         PropVariantClear(&v);
         props->Release();
      }
      return result;
   }

   void SetupRouting(DWORD mask)
   {
      if (mask == 0)
         mask = m_nChannels >= 8 ? 0x63F : m_nChannels >= 6 ? 0x60F : 0x3;
      // Channel order in the stream follows the order of the bits set in the mask
      struct Bit { DWORD bit; const char* names[3]; };
      static const Bit bits[] = {
         { SPEAKER_FRONT_LEFT, { "L", "FL", "FRONTLEFT" } },
         { SPEAKER_FRONT_RIGHT, { "R", "FR", "FRONTRIGHT" } },
         { SPEAKER_FRONT_CENTER, { "C", "FC", "CENTER" } },
         { SPEAKER_LOW_FREQUENCY, { "SUB", "LFE", "SUBWOOFER" } },
         { SPEAKER_BACK_LEFT, { "RL", "BL", "REARLEFT" } },
         { SPEAKER_BACK_RIGHT, { "RR", "BR", "REARRIGHT" } },
         { SPEAKER_FRONT_LEFT_OF_CENTER, { "FLC", "FLC", "FLC" } },
         { SPEAKER_FRONT_RIGHT_OF_CENTER, { "FRC", "FRC", "FRC" } },
         { SPEAKER_BACK_CENTER, { "RC", "BC", "REARCENTER" } },
         { SPEAKER_SIDE_LEFT, { "SL", "SL", "SIDELEFT" } },
         { SPEAKER_SIDE_RIGHT, { "SR", "SR", "SIDERIGHT" } },
      };
      std::vector<const Bit*> order;
      for (const Bit& b : bits)
         if (mask & b.bit)
            order.push_back(&b);
      m_roles.assign(m_nChannels, NONE);
      auto indexOf = [&](const std::string& name) -> int
      {
         const std::string n = Lower(name);
         for (size_t i = 0; i < order.size() && i < static_cast<size_t>(m_nChannels); i++)
            for (const char* alias : order[i]->names)
               if (Lower(alias) == n)
                  return static_cast<int>(i);
         return -1;
      };
      std::string front, rear;
      auto assign = [&](const std::vector<std::string>& list, Role role, std::string& desc)
      {
         for (const std::string& ch : list)
         {
            const int idx = indexOf(ch);
            if (idx < 0)
            {
               LOGW("Unknown or unavailable output channel: "s + ch);
               continue;
            }
            m_roles[idx] = role;
            desc += (desc.empty() ? "" : " ") + ch;
         }
      };
      assign(settings.frontChannels, FRONT, front);
      assign(settings.rearChannels, REAR, rear);
      const int sub = indexOf("SUB");
      if (sub >= 0 && m_roles[sub] == NONE)
         m_roles[sub] = SUB;
      m_routingDesc = "front exciters: " + (front.empty() ? "none"s : front) + ", rear exciters: " + (rear.empty() ? "none"s : rear) + (sub >= 0 ? ", bass shaker: SUB" : "");
   }

   bool LoadSounds()
   {
      const std::filesystem::path folder = PluginFolder() / "sounds";
      const bool ok = LoadWav(folder / "impact.wav", m_rate, m_impact);
      if (!LoadWav(folder / "gear.wav", m_rate, m_gearSound))
         LOGW("Missing gear.wav, gear motor disabled");
      return ok && !m_impact.data.empty();
   }

   void Mix(float* out, UINT32 frames)
   {
      std::fill(out, out + static_cast<size_t>(frames) * m_nChannels, 0.f);

      // Live settings, read once per buffer
      const float rate = static_cast<float>(m_rate);
      m_lowCut.Update(std::clamp(lowCutProp_Get(), 0.f, 200.f), rate);
      const float shakerLevel = std::max(0.f, shakerProp_Get());
      const float gearLevel = std::max(0.f, gearProp_Get());
      const float shakerFreq = std::clamp(shakerFreqProp_Get(), 10.f, 200.f);
      const float shakerPulse = std::clamp(shakerPulseProp_Get(), 0.f, 30.f);
      const float balance = std::clamp(balanceProp_Get(), -1.f, 1.f);
      const float gains[4] = { 0.f, balance > 0.f ? 1.f - balance : 1.f, balance < 0.f ? 1.f + balance : 1.f, std::clamp(subProp_Get(), 0.f, 1.f) };
      const float dPhase = 2.f * PI * shakerFreq / rate;
      const float dPhase2 = 2.f * PI * shakerFreq * 1.6f / rate;
      const float dPulse = 2.f * PI * shakerPulse / rate;
      const float smooth = 1.f / (0.03f * rate); // ~30ms level ramp to avoid clicks

      std::lock_guard lock(m_mutex);
      const uint64_t now = GetTickCount64();
      for (MotorState* m : { &m_shaker, &m_gear })
         if (m->offAt != 0 && now >= m->offAt)
         {
            m->intensity = 0.f;
            m->offAt = 0;
         }
      for (UINT32 i = 0; i < frames; i++)
      {
         // Thumps (impact sample with optional length cut and low cut)
         float thump = 0.f;
         for (auto it = m_voices.begin(); it != m_voices.end();)
         {
            float g = it->gain;
            if (it->pos >= it->fadeStart && it->end > it->fadeStart)
               g *= 1.f - static_cast<float>(it->pos - it->fadeStart) / static_cast<float>(it->end - it->fadeStart);
            thump += it->sound->data[it->pos] * g;
            if (++it->pos >= it->end)
               it = m_voices.erase(it);
            else
               ++it;
         }
         thump = m_lowCut.Process(thump);

         // Shaker motor: synthesized rumble (pitch + motor-like pulse), level follows live setting
         float s = thump;
         {
            const float target = m_shaker.intensity * shakerLevel;
            const float d = target - m_shaker.level;
            m_shaker.level = std::abs(d) < smooth ? target : m_shaker.level + (d > 0 ? smooth : -smooth);
            if (m_shaker.level > 0.f)
            {
               const float tone = 0.8f * std::sin(m_phase) + 0.2f * std::sin(m_phase2);
               const float pulse = shakerPulse > 0.f ? 0.6f + 0.4f * std::sin(m_pulsePhase) : 1.f;
               s += tone * pulse * m_shaker.level * 0.95f;
            }
            m_phase += dPhase;
            m_phase2 += dPhase2;
            m_pulsePhase += dPulse;
            if (m_phase > 2.f * PI) m_phase -= 2.f * PI;
            if (m_phase2 > 2.f * PI) m_phase2 -= 2.f * PI;
            if (m_pulsePhase > 2.f * PI) m_pulsePhase -= 2.f * PI;
         }

         // Gear motor: looped sample
         if (!m_gearSound.data.empty())
         {
            const float target = m_gear.intensity * gearLevel;
            const float d = target - m_gear.level;
            m_gear.level = std::abs(d) < smooth ? target : m_gear.level + (d > 0 ? smooth : -smooth);
            if (m_gear.level > 0.f)
            {
               s += m_gearSound.data[m_gear.pos] * m_gear.level;
               if (++m_gear.pos >= m_gearSound.data.size())
                  m_gear.pos = 0;
            }
         }

         s = std::clamp(s, -1.f, 1.f);
         float* frame = out + static_cast<size_t>(i) * m_nChannels;
         for (int c = 0; c < m_nChannels; c++)
            frame[c] = s * gains[m_roles[c]];
      }
   }

   std::thread m_thread;
   std::atomic<bool> m_stop { false };
   std::atomic<bool> m_ready { false };
   std::atomic<bool> m_failed { false };
   std::mutex m_mutex;
   std::vector<Voice> m_voices;
   Sound m_impact, m_gearSound;
   MotorState m_shaker, m_gear;
   HighPass m_lowCut;
   float m_phase = 0.f, m_phase2 = 0.f, m_pulsePhase = 0.f;
   int m_nChannels = 2;
   int m_rate = 48000;
   std::vector<int> m_roles;
   std::string m_deviceName, m_routingDesc;
};

static std::unique_ptr<AudioEngine> audio;

///////////////////////////////////////////////////////////////////////////////
// DOF config tool ini parsing: table row -> triggers

struct Trigger
{
   Port port = Port::None;
   int durationMs = 0;   // 0 = follow the trigger state
   float intensity = 1.f;
};

static std::unordered_map<std::string, std::vector<Trigger>> triggers; // key: type letter + index, e.g. "S15"
static std::atomic<bool> configHasFlippers { false }; // when the DOF config drives flippers, flipper buttons are ignored
static std::unordered_map<std::string, int> lastValues;
static std::map<Port, uint64_t> lastImpact;
static std::mutex triggerMutex;

static void ParseEffect(const std::string& effect, Port port, int& added)
{
   // DOF effect syntax (subset): <trigger> [duration ms] [I<0..48>] [Blink] [M<ms>] [Max<ms>] ...
   // Trigger: S12, W34, L56, E101, G2, possibly combined with '|'
   if (Lower(effect).find("invert") != std::string::npos)
      return; // inverted effects (output on while trigger is off) make no sense for impacts
   std::istringstream ss(effect);
   std::string tok;
   std::vector<std::string> keys;
   Trigger t;
   t.port = port;
   bool first = true;
   while (ss >> tok)
   {
      if (first)
      {
         first = false;
         for (const std::string& k : Split(tok, '|'))
         {
            std::string key = Trim(k);
            if (key.size() >= 2 && std::isalpha(static_cast<unsigned char>(key[0])) && std::isdigit(static_cast<unsigned char>(key[1])))
            {
               key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0])));
               keys.push_back(key);
            }
         }
         if (keys.empty())
            return; // ON, conditions, or unsupported trigger
         continue;
      }
      const std::string l = Lower(tok);
      if (std::isdigit(static_cast<unsigned char>(l[0])))
      {
         if (t.durationMs == 0)
            try { t.durationMs = std::stoi(l); } catch (...) { }
      }
      else if (l[0] == 'i' && l.size() > 1 && std::isdigit(static_cast<unsigned char>(l[1])))
      {
         try { t.intensity = std::clamp(std::stoi(l.substr(1)) / 48.f, 0.f, 1.f); } catch (...) { }
      }
   }
   std::lock_guard lock(triggerMutex);
   for (const std::string& k : keys)
   {
      triggers[k].push_back(t);
      added++;
   }
}

static void LoadTriggers(const std::string& romName, const std::string& tableName)
{
   {
      std::lock_guard lock(triggerMutex);
      triggers.clear();
      lastValues.clear();
   }
   configHasFlippers = false;
   if (settings.dofConfig.empty())
      return;
   std::ifstream f(settings.dofConfig);
   if (!f)
   {
      LOGW("Cannot open DOF config "s + settings.dofConfig);
      return;
   }
   const std::string rom = Lower(romName);
   const std::string table = Lower(tableName);
   std::string line, bestRow, bestName;
   bool inConfig = false;
   while (std::getline(f, line))
   {
      if (!line.empty() && line[0] == '[')
      {
         inConfig = Lower(line).starts_with("[config dof]") || Lower(line).starts_with("[config outs]");
         continue;
      }
      if (!inConfig)
         continue;
      const size_t comma = line.find(',');
      if (comma == std::string::npos)
         continue;
      const std::string name = Lower(Trim(line.substr(0, comma)));
      // Exact rom match wins, then the longest config name that prefixes the rom name (afm for afm_113b), then the table name
      if (!rom.empty() && name == rom)
      {
         bestRow = line;
         bestName = name;
         break;
      }
      const bool prefix = !rom.empty() && rom.starts_with(name) && rom.size() > name.size() && (rom[name.size()] == '_' || std::isdigit(static_cast<unsigned char>(rom[name.size()])));
      const bool tableMatch = !table.empty() && name == table;
      if ((prefix || tableMatch) && name.size() > bestName.size())
      {
         bestRow = line;
         bestName = name;
      }
   }
   if (bestRow.empty())
   {
      LOGI("No SSF config line for rom '"s + romName + "' / table '" + tableName + "' in " + settings.dofConfig + " (flipper buttons only)");
      return;
   }
   const std::vector<std::string> cols = Split(bestRow, ',');
   int added = 0;
   for (size_t c = 1; c < cols.size(); c++)
   {
      const auto it = settings.columns.find(static_cast<int>(c));
      if (it == settings.columns.end() || it->second == Port::None)
         continue;
      const std::string cell = Trim(cols[c]);
      if (cell.empty() || cell == "0")
         continue;
      const int before = added;
      for (const std::string& effect : Split(cell, '/'))
         ParseEffect(Trim(effect), it->second, added);
      if (it->second == Port::Flipper && added > before)
         configHasFlippers = true;
   }
   LOGI("Loaded "s + std::to_string(added) + " SSF triggers from config line '" + bestName + "'"
      + (configHasFlippers ? " (flipper coils drive flipper impacts)" : " (flipper buttons drive flipper impacts)"));
}

static void FireImpact(Port port, float intensity)
{
   const uint64_t now = GetTickCount64();
   {
      std::lock_guard lock(triggerMutex);
      uint64_t& last = lastImpact[port];
      if (now - last < static_cast<uint64_t>(std::max(0, settings.minIntervalMs)))
         return;
      last = now;
   }
   if (audio)
      audio->Impact(masterProp_Get() * PortLevel(port) * intensity);
}

static void OnDOFEvent(char type, int index, int value)
{
   const std::string key = std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(type)))) + std::to_string(index);
   std::vector<Trigger> list;
   int previous = 0;
   {
      std::lock_guard lock(triggerMutex);
      const auto it = triggers.find(key);
      if (it == triggers.end())
         return;
      list = it->second;
      int& last = lastValues[key];
      previous = last;
      last = value;
   }
   const bool on = value != 0;
   const bool rising = on && previous == 0;
   for (const Trigger& t : list)
   {
      if (logEventsProp_Get() && (on != (previous != 0)))
         LOGI("Event "s + key + "=" + std::to_string(value) + " -> " + PortName(t.port) + (on ? " ON" : " OFF") + " (" + std::to_string(t.durationMs) + " ms, intensity " + std::to_string(t.intensity) + ")");
      switch (t.port)
      {
      case Port::Shaker:
      case Port::Gear:
         if (audio)
         {
            if (on)
            {
               const int duration = t.durationMs > 0 ? static_cast<int>(t.durationMs * (t.port == Port::Shaker ? std::clamp(shakerLengthProp_Get(), 0.1f, 5.f) : 1.f)) : 0;
               audio->Motor(t.port, t.intensity, duration);
            }
            else if (t.durationMs == 0)
               audio->MotorOff(t.port);
         }
         break;
      default:
         if (rising)
            FireImpact(t.port, t.intensity);
         break;
      }
   }
}

///////////////////////////////////////////////////////////////////////////////
// Game lifecycle

static std::unique_ptr<PinballPlugin::Controller::CtrlItemConsumer<ControllerDef>> controllers;
static std::unique_ptr<B2SPluginEventStream> eventStream;

static void SetupEvents()
{
   eventStream = nullptr;
   if (!gameRunning)
      return;
   const ControllerDef controller = controllers->With([](const std::vector<ControllerDef>& items) { return items.empty() ? ControllerDef {} : items.front(); });
   VPXTableInfo tableInfo {};
   vpxApi->GetTableInfo(&tableInfo);
   const std::string tablePath = tableInfo.path ? tableInfo.path : "";
   const std::string tableName = std::filesystem::path(tablePath).stem().string();
   std::string rom;
   if (controller.gameId != nullptr)
      rom = std::string(PinballPlugin::Controller::CtrlGetGameKey(controller.gameId));
   LoadTriggers(rom, tableName);
   if (controller.endpointId != 0)
      eventStream = std::make_unique<B2SPluginEventStream>(msgApi, endpointId, controller, [](char type, int index, int value) { OnDOFEvent(type, index, value); });
}

static void MSGPIAPI OnActionChanged(const unsigned int, void*, void* msgData)
{
   if (!gameRunning || !flipperButtonsProp_Get() || configHasFlippers || msgData == nullptr)
      return;
   const VPXActionEvent* ev = static_cast<const VPXActionEvent*>(msgData);
   if (ev->isPressed && (ev->action == VPXACTION_LeftFlipper || ev->action == VPXACTION_RightFlipper))
      FireImpact(Port::Flipper, 1.f);
}

static void MSGPIAPI OnGameStart(const unsigned int, void*, void*)
{
   gameRunning = true;
   LoadSettings();
   char buf[256];
   snprintf(buf, sizeof(buf), "Levels: master %.2f, flipper %.2f, sling %.2f, bumper %.2f, knocker %.2f, shaker %.2f, gear %.2f, balance %.2f, sub %.2f; shaker %.0f Hz pulse %.1f Hz length x%.2f; thump length %.2f low cut %.0f Hz",
      masterProp_Get(), flipperProp_Get(), slingProp_Get(), bumperProp_Get(), knockerProp_Get(), shakerProp_Get(), gearProp_Get(), balanceProp_Get(), subProp_Get(),
      shakerFreqProp_Get(), shakerPulseProp_Get(), shakerLengthProp_Get(), thumpLengthProp_Get(), lowCutProp_Get());
   LOGI(std::string(buf));
   audio = std::make_unique<AudioEngine>();
   if (!audio->Start())
   {
      LOGE("SSF Impact disabled: audio output could not be started");
      audio = nullptr;
   }
   SetupEvents();
}

static void MSGPIAPI OnGameEnd(const unsigned int, void*, void*)
{
   gameRunning = false;
   eventStream = nullptr;
   if (audio)
   {
      audio->AllOff();
      audio->Stop();
      audio = nullptr;
   }
}

} // namespace SSFImpact

using namespace SSFImpact;

MSGPI_EXPORT void MSGPIAPI SSFImpactPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   msgApi = api;
   endpointId = sessionId;
   LPISetup(endpointId, msgApi);

   for (MsgSettingDef* prop : allProps)
      msgApi->RegisterSetting(endpointId, prop);

   const unsigned int getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API);
   msgApi->BroadcastMsg(endpointId, getVpxApiId, &vpxApi);
   msgApi->ReleaseMsgID(getVpxApiId);

   controllers = std::make_unique<PinballPlugin::Controller::CtrlItemConsumer<ControllerDef>>(
      msgApi, endpointId, CTLPI_CONTROLLERS_GET_MSG, CTLPI_CONTROLLERS_ON_CHG_MSG,
      [](std::vector<ControllerDef>& items)
      {
         // Prefer a PinMAME controller (solenoid events), otherwise keep the first one (B2S 'E' events)
         const ControllerDef* selected = nullptr;
         for (const ControllerDef& c : items)
         {
            if (PinballPlugin::Controller::CtrlGetGameNamespace(c.gameId) == "pinmame")
            {
               selected = &c;
               break;
            }
            if (selected == nullptr)
               selected = &c;
         }
         if (selected == nullptr)
         {
            items.clear();
            return;
         }
         const ControllerDef keep = *selected;
         items.clear();
         items.push_back(keep);
      },
      []() { eventStream = nullptr; }, []() { SetupEvents(); });
   controllers->Subscribe();

   msgApi->SubscribeMsg(endpointId, onGameStartId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START), OnGameStart, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameEndId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END), OnGameEnd, nullptr);
   msgApi->SubscribeMsg(endpointId, onActionChangedId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_ACTION_CHANGED), OnActionChanged, nullptr);
}

MSGPI_EXPORT void MSGPIAPI SSFImpactPluginUnload()
{
   msgApi->UnsubscribeMsg(onGameStartId, OnGameStart, nullptr);
   msgApi->UnsubscribeMsg(onGameEndId, OnGameEnd, nullptr);
   msgApi->UnsubscribeMsg(onActionChangedId, OnActionChanged, nullptr);
   msgApi->ReleaseMsgID(onGameStartId);
   msgApi->ReleaseMsgID(onGameEndId);
   msgApi->ReleaseMsgID(onActionChangedId);
   eventStream = nullptr;
   if (audio)
   {
      audio->Stop();
      audio = nullptr;
   }
   controllers->Unsubscribe();
   controllers = nullptr;
   gameRunning = false;
   msgApi = nullptr;
   vpxApi = nullptr;
}
