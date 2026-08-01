// ==================== OPTIMIZACIONES ====================
#pragma once
#if defined(CONFIG_IDF_TARGET_ESP32)
    typedef int16_t v4i16 __attribute__((vector_size(8))); typedef uint16_t v4u16 __attribute__((vector_size(8)));
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
    typedef int16_t v4i16 __attribute__((vector_size(8))); typedef uint16_t v4u16 __attribute__((vector_size(8)));
    typedef int32_t v4i32 __attribute__((vector_size(16))); typedef uint32_t v4u32 __attribute__((vector_size(16)));
#endif
#pragma GCC optimize ("Ofast") 
#pragma GCC optimize ("omit-frame-pointer", "tree-vectorize", "unroll-loops")
// ==================== INCLUDES ====================
#include "LittleFS.h"
#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "soc/ledc_reg.h"
#include "esp_intr_alloc.h"
#if defined(CONFIG_IDF_TARGET_ESP32)
    #include "BluetoothA2DPSource.h"
#endif
#include "Sample.h"
#include "efectos.h"
// ==================== DEFINICIONES ====================
#define NDEBUG
#define UNASSIGNED -1      // Canal vacío o Slot de control disponible
#define NONE       -1      // Internal Sample PROGMEM
#define RAM_MARGIN 10      
#define MAX_VOICES 32         
#define MAX_SAMPLES 16 
#define MAX_CHANNELS 16
#define ENV_MAX 268435456 
#define _SAMPLERATE 44100
#define gpio_t gpio_num_t
#define RENDER_SAMPLES 512
#define FILTER_ALPHA 4915   // 0.15 * 32768
#define FILTER_BETA  27853  // 0.85 * 32768
#define FILTER_THRESHOLD_FIXED 98304  // 1.5 * 65536 (en Q16.16)
#define cubicInterpolate(y0,y1,y2,y3,x) ({int32_t a=((((y1-y2)*3)+y3-y0)>>1); int32_t b=(y0-y1+((y2-y0)>>1)-a); (((((((a*(x))>>16)+b)*(x))>>16)+((y2-y0)>>1))*(x)>>16)+y1;})
#define checkChannel(c) if ((c) >= MAX_CHANNELS) return
#define stopSound allNoteOff
#define MESSAGES             
#if defined MESSAGES
    #define printLine(x)   Serial.println(x)
#else
    #define printLine(x)
#endif
#define setSound setInstrument
#if defined(CONFIG_IDF_TARGET_ESP32)
    #define SPEED_MODE  LEDC_HIGH_SPEED_MODE
    #define REG_SPEED   REG_WRITE(LEDC_INT_ENA_REG, REG_READ(LEDC_INT_ENA_REG) | LEDC_HSTIMER0_OVF_INT_ENA)
#else
    #define SPEED_MODE LEDC_LOW_SPEED_MODE
    #define REG_SPEED  REG_WRITE(LEDC_INT_ENA_REG, REG_READ(LEDC_INT_ENA_REG) | LEDC_LSTIMER0_OVF_INT_ENA)
#endif
// ==================== ESTRUCTURAS ====================
enum EnvState { ENV_IDLE, ENV_ATTACK, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE };
enum SynthOutputMode { MODE_I2S, MODE_PWM, MODE_BT };
struct SampleData 
{   String name="";
    uint32_t length = 0;
    uint32_t sampleRate = _SAMPLERATE;
    uint32_t loopStart = 0; 
    uint32_t loopEnd = 0;
    int16_t* data = nullptr;
    uint8_t rootNote = 60;   
    int8_t fileNum = NONE;
};
struct Channel { float bendFactor = 1.0f; int16_t sampleId = UNASSIGNED; uint8_t volume = 127;};
struct Voice 
{   uint64_t samplePos16 = 0;
    uint32_t sampleInc16 = 65536;
    uint32_t currEnvVal = 0;
    uint32_t rateAttack = 2000000;
    uint32_t rateDecay = 500000;
    uint32_t rateRelease = 100000;
    uint32_t levelSustain = ENV_MAX;
    uint32_t sampleLoopStart = 0;
    uint32_t sampleLoopEnd = 0;
    uint32_t sustainSamples = 0;    
    uint32_t startTime = 0;
    uint32_t fadeInSamples = 0;     // Muestras de fade-in real
    uint32_t fadeInCounter = 0;
    int32_t filterPrev=0;
    int16_t curSampleId = UNASSIGNED;
    uint8_t vol = 127, midiNote = 60; // Se mantienen uint8_t para optimizar espacio del bloque de voces
    volatile bool active = false;
    bool autoRelease = false;
    EnvState envState = ENV_IDLE;
};
// ==================== VARIABLES GLOBALES ====================
#if defined(CONFIG_IDF_TARGET_ESP32)
BluetoothA2DPSource a2dp_source;
#endif
SampleData registeredSamples[MAX_SAMPLES];
Voice voices[MAX_VOICES];
Channel channels[MAX_CHANNELS];
volatile uint32_t globalClock = 0; 
volatile int pwmActiveBuf = 0;
volatile int pwmReadIdx = 0;
volatile int _masterVolume = 127;
int pwmBlockSamples = 512; 
int countInternals = 0;
int countSamples = 0;
int16_t* pwmPingPongBuf[2] = {nullptr, nullptr};

int8_t currentMode = MODE_I2S; 
TaskHandle_t _synthTaskHandle; 
i2s_chan_handle_t tx_handle = NULL;
SemaphoreHandle_t semPWM = NULL;
char** _wavInstr=nullptr;
// ==================== FUNCIONES AUXILIARES ====================
float iSqrt(float x) { uint32_t i=*(uint32_t*)&x; float xhalf = 0.5f * x; i = 0x5f3759df - (i >> 1); x = *(float*)&i; return x * (1.5f - xhalf * x * x); }
void infoMemory() 
{   printLine("RAM total: " + String(ESP.getHeapSize()) + " RAM Libre: " + String(ESP.getFreeHeap()));
    #if defined(CONFIG_SPIRAM_BOOT_INIT)
    printLine("PSRAM total: " + String(ESP.getPsramSize())+ " PSRAM Libre: " + String(ESP.getFreePsram()));
    #endif
}
void printStatus() 
{    printLine("\n=== REPORTE DE ESTADO DEL SINTETIZADOR ===");
     printLine("--- ASIGNACIÓN DE CANALES ---");
    for (int c = 0; c < MAX_CHANNELS; c++) 
     {  int16_t currentSlot = channels[c].sampleId;
        if (currentSlot != UNASSIGNED && registeredSamples[currentSlot].data != nullptr)   
        {   String tipo = (registeredSamples[currentSlot].fileNum == -1) ? " (Flash)" : " (RAM)";
            printLine("Canal [" + String(c) + "] -> Slot [" + String(currentSlot) + "]: " + registeredSamples[currentSlot].name + tipo);
        } 
        else { printLine("Canal [" + String(c) + "] -> [Vacío / Sin Instrumento]"); }
    }
    printLine("---------------------------------");
    printLine("--- CONTROL DE SLOTS EN MEMORIA ---");
    int slotsOcupados = 0; 
    for (int s = 0; s < countSamples; s++) 
      { if (registeredSamples[s].data != nullptr) 
        {   slotsOcupados++;
            String origenStr = "";
            if (registeredSamples[s].fileNum == NONE) { origenStr = "PROGMEM (Fijo)"; } 
            else { origenStr = "LittleFS WAV #" + String(registeredSamples[s].fileNum); }
         printLine("Slot["+String(s)+"] | Origen: " + origenStr + " | Nombre: " + registeredSamples[s].name + " | Tamaño: " + String(registeredSamples[s].length) + " Bytes" + " | SR: " + String(registeredSamples[s].sampleRate) + "Hz");
        } 
        else { printLine("Slot [" + String(s) + "] | [Disponible]"); }
    }
    printLine("---------------------------------");
    printLine("Resumen: " + String(slotsOcupados) + " / " + String(countSamples) + " slots de descriptores ocupados.");
    printLine("--- ESTADO DE MEMORIA DEL HARDWARE ---");
    printLine("Heap Total Libre: " + String(ESP.getFreeHeap() / 1024.0, 2) + " KB");
#if defined(CONFIG_IDF_TARGET_ESP32S3) && defined(BOARD_HAS_PSRAM)
    printLine("RAM Interna Libre: " + String(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024.0, 2) + " KB");
    printLine("PSRAM Externa Libre: " + String(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024.0, 2) + " KB");
#endif
    printLine("=========================================\n");
}
// ==================== GESTIÓN DE ARCHIVOS WAV Y GESTIÓN DINÁMICA ====================
int countFiles() {
    int counter = 0; 
    File root = LittleFS.open("/");
    while (root.openNextFile()) { counter++; }
    return counter;
}

void listInstruments(bool imprimir = true) {
    int counter = countFiles() + countInternals; 
    File file, root = LittleFS.open("/");
    _wavInstr = new char*[counter]; 
    for (int i = countInternals; i < counter; i++) { 
        file = root.openNextFile();
        _wavInstr[i] = new char[strlen(file.name()) + 1]; 
        strcpy(_wavInstr[i], strtok((char*)file.name(), "."));
        if (imprimir) { printLine(String(i) + " " + _wavInstr[i]); }
    }
}

int registerSample(String name, const int16_t* data, uint32_t length, uint32_t loopIni, uint32_t loopFin, uint32_t sampleRate, int rootNote, int16_t fileNum=NONE) {
    registeredSamples[countSamples].name = name;
    registeredSamples[countSamples].data = (int16_t*)data;
    registeredSamples[countSamples].length = length;
    registeredSamples[countSamples].sampleRate = sampleRate;
    registeredSamples[countSamples].rootNote = (uint8_t)rootNote;
    registeredSamples[countSamples].loopStart = loopIni;
    registeredSamples[countSamples].loopEnd = loopFin;
    registeredSamples[countSamples].fileNum = fileNum; 
    if (fileNum == NONE)
      { _wavInstr = (char**)realloc(_wavInstr, (countSamples + 1) * sizeof(char*));
        _wavInstr[countSamples] = new char[name.length() + 1];
        strcpy(_wavInstr[countSamples], name.c_str());
        printLine(String(countSamples) + " " + _wavInstr[countSamples]);
        countInternals++;  
    }
    return countSamples++;
}

int16_t findLoadedSample(int num) {  for (int i = countInternals; i < countSamples; i++) { if (registeredSamples[i].fileNum == num)  return i; }   return -1; }

int16_t loadWav(int num) 
{   int existingSample = findLoadedSample(num);
    if (existingSample != NONE) return existingSample;
    File file = LittleFS.open("/" + String(_wavInstr[num]) + ".wav", "r");
    if (!file) return -1;
    uint32_t loopIni, loopFin, rate, tamBytes;
    uint8_t rootNote;
    file.seek(24);  file.read((uint8_t*)&rate, 4);
    file.seek(58);  file.read((uint8_t*)&rootNote, 1);
    file.seek(90);  file.read((uint8_t*)&loopIni, 4);
    file.seek(94);  file.read((uint8_t*)&loopFin, 4);
    file.seek(110); file.read((uint8_t*)&tamBytes, 4);
    int16_t* ptrData = nullptr;
    printLine("ram libre: " + String(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)) + " ram solicitada: " + String(tamBytes));
    if (heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) >= tamBytes) { ptrData = (int16_t*)malloc(tamBytes); }
#if defined(CONFIG_IDF_TARGET_ESP32S3) && defined(BOARD_HAS_PSRAM)
    if (!ptrData) { if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > tamBytes) { ptrData = (int16_t*)heap_caps_malloc(tamBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); } }
#endif
    if (!ptrData) { printLine("Memoria insuficiente para cargar: " + String(_wavInstr[num])); file.close(); return -1; }
    else { file.seek(114);
           file.read((uint8_t*)ptrData, tamBytes);
           file.close();
           return registerSample(String(_wavInstr[num]), ptrData, tamBytes, loopIni, loopFin, rate, rootNote, num);
         }
}
// ==================== FUNCIONES DEL SINTETIZADOR ====================
void allNoteOff() {  for (int i = 0; i < MAX_VOICES; i++){ if (voices[i].active) { voices[i].active = false ; } } } 

void allNoteOff(int channelIdx) 
{   checkChannel(channelIdx);
    int16_t targetSampleId = channels[channelIdx].sampleId;
    for (int i = 0; i < MAX_VOICES; i++) { if (voices[i].active && voices[i].curSampleId == targetSampleId) { voices[i].envState = ENV_RELEASE; } }
}

void unsetInstrument(int channelIdx) 
{   checkChannel(channelIdx);
    int currentSlot = channels[channelIdx].sampleId;
    if (currentSlot == UNASSIGNED || registeredSamples[currentSlot].fileNum == NONE) return;
    allNoteOff();
    bool sampleInUseByOtherChannel = false;
    for (int i = 0; i < MAX_CHANNELS; i++) 
      { if (i != channelIdx && channels[i].sampleId == currentSlot) { sampleInUseByOtherChannel = true; break; } }
        if (!sampleInUseByOtherChannel)  
          {  printLine("Liberando RAM del instrumento dinámico: " + String(registeredSamples[currentSlot].name));
             free(registeredSamples[currentSlot].data); 
             registeredSamples[currentSlot].data = nullptr; 
             registeredSamples[currentSlot].fileNum = NONE;
             registeredSamples[currentSlot].name = "";
          }
    else { printLine("Instrumento '" + registeredSamples[currentSlot].name + "' es interno. Queda en Flash."); }
    channels[channelIdx].sampleId = UNASSIGNED; 
}

void setInstrument(int channelIdx, int16_t sampleId) 
{   checkChannel(channelIdx);
    if (channels[channelIdx].sampleId != UNASSIGNED) { unsetInstrument(channelIdx); }    
    int16_t allocatedSlot = UNASSIGNED;  
    if (sampleId >= 0 && sampleId < countInternals) { allocatedSlot = sampleId; printLine("Canal [" + String(channelIdx) + "] -> Asignado Fijo (Flash): " + registeredSamples[allocatedSlot].name); }
    else 
     {  allocatedSlot = loadWav(sampleId);
        if (allocatedSlot != -1) { printLine("Canal [" + String(channelIdx) + "] -> Asignado Dinámico (RAM): " + registeredSamples[allocatedSlot].name); }
        else { allocatedSlot = UNASSIGNED; }
     }
    channels[channelIdx].sampleId = allocatedSlot;
}

void noteOff(int channelIdx, int note) 
{   checkChannel(channelIdx);
    int16_t targetSampleId = channels[channelIdx].sampleId;
    for (int i = 0; i < MAX_VOICES; i++) 
        { if (voices[i].active && voices[i].curSampleId == targetSampleId && voices[i].midiNote == note) { voices[i].envState = ENV_RELEASE; } }
}

int findFreeVoice() 
{   int bestCandidate = 0;
    uint32_t lowestPriority = 0xFFFFFFFF;
    for (int i = 0; i < MAX_VOICES; i++) 
 	{ if (!voices[i].active) return i;
	  uint32_t stateWeight;
          switch (voices[i].envState) 
               {  case ENV_RELEASE: stateWeight = 1000; break; 
                  case ENV_DECAY:   stateWeight = 5000; break;
                  case ENV_SUSTAIN: stateWeight = 5000; break;
                  case ENV_ATTACK:  stateWeight = 10000; break; 
                  default:          stateWeight = 0; break;
               }
         uint32_t currentPriority = stateWeight + (globalClock - voices[i].startTime);
         if (currentPriority < lowestPriority) { lowestPriority = currentPriority; bestCandidate = i; }
       }
  return bestCandidate;
}

// ==================== FUNCIONES DEL SINTETIZADOR ====================

void noteOn(int channelIdx, int note, int velocity = 100, int durationMs = 0) 
{   
   checkChannel(channelIdx);
   SampleData* sData = &registeredSamples[channels[channelIdx].sampleId];
   if (!sData->data) return;
    
    int vIdx = findFreeVoice();
    Voice* vo = &voices[vIdx];
    vo->active = false;                
    vo->curSampleId = channels[channelIdx].sampleId;
    vo->vol = (uint8_t)((uint32_t)velocity * channels[channelIdx].volume / 127);
    vo->samplePos16 = vo->currEnvVal = vo->filterPrev = 0;
    vo->startTime = globalClock++;
    vo->envState = ENV_ATTACK;
    vo->midiNote = note<0 ? sData->rootNote : (uint8_t)note;
    float rateAdj = (float)sData->sampleRate * (1.0f / (float)_SAMPLERATE);   

  if (note<0) {         // Comportamiento heredado de playSound: sin loops, sin fade-in
        vo->sampleLoopStart = 0;
        vo->sampleLoopEnd   = sData->length;
        vo->fadeInSamples   = 0;
        vo->fadeInCounter   = 0;
        vo->sampleInc16 = (uint32_t)(rateAdj * 65536.0f);
    } else {     // Comportamiento normal de noteOn
        vo->sampleLoopStart = sData->loopStart;
        vo->sampleLoopEnd   = (sData->loopEnd > 0) ? sData->loopEnd : sData->length;
        vo->fadeInSamples   = 4096;
        vo->fadeInCounter   = 0;
        float pitchFactor = expf(0.057762265f * ((float)note - (float)sData->rootNote));
        uint32_t baseInc  = (uint32_t)(pitchFactor * rateAdj * 65536.0f);
        vo->sampleInc16   = (uint32_t)((float)baseInc * channels[channelIdx].bendFactor);
    }
        
    vo->autoRelease = (durationMs > 0);
    vo->sustainSamples = 0;
    if (vo->autoRelease) {   vo->sustainSamples = (uint32_t)(((float)durationMs * (float)_SAMPLERATE) * 0.001f);   }
    vo->active = true;
}

// Wrapper de compatibilidad: playSound ahora es solo un alias de noteOn con rootNote
inline void playSound(int channelIdx, int velocity = 100) {    noteOn(channelIdx, -1, velocity, 0); }

void pitchBend(int channelIdx, uint16_t bendValue) 
{   checkChannel(channelIdx);
    float bendNormalized = ((float)bendValue - 8192.0f) * 0.0001220703125f; // Multiplicar por 1/8192 es más rápido que dividir
    const float maxSemitones = 2.0f;      
    channels[channelIdx].bendFactor = expf(0.057762265f * (bendNormalized * maxSemitones)); 
    uint16_t targetSampleId = channels[channelIdx].sampleId;
    SampleData* sData = &registeredSamples[targetSampleId];
    if (!sData->data) return;
    
    float rateAdj = (float)sData->sampleRate * (1.0f / (float)_SAMPLERATE);
    float bendFactor = channels[channelIdx].bendFactor;
    
    for (int i = 0; i < MAX_VOICES; i++)      
        {   if (voices[i].active && voices[i].curSampleId == targetSampleId) 
	      { float pitchFactor = expf(0.057762265f * ((float)voices[i].midiNote - (float)sData->rootNote));   
            	uint32_t baseInc = (uint32_t)(pitchFactor * rateAdj * 65536.0f);
            	voices[i].sampleInc16 = (uint32_t)((float)baseInc * bendFactor); 
              }
        }
}

void volumeChannel(int channelIdx, int volume) { if (channelIdx < MAX_CHANNELS) { channels[channelIdx].volume = (volume > 127) ? 127 : volume; } }
void setVolume(int volume) { _masterVolume = (volume > 127) ? 127 : volume; }
// ==================== FUNCIONES DEL MOTOR DE AUDIO ====================
static IRAM_ATTR void ledcISR(void *user_ctx) 
{   uint32_t int_st = REG_READ(LEDC_INT_ST_REG);
    bool handled = false;
    #if defined(CONFIG_IDF_TARGET_ESP32) 
    if (int_st & LEDC_HSTIMER0_OVF_INT_ST) { REG_WRITE(LEDC_INT_CLR_REG, LEDC_HSTIMER0_OVF_INT_CLR); handled = true;  }
    #else  
    if (int_st & LEDC_LSTIMER0_OVF_INT_ST) { REG_WRITE(LEDC_INT_CLR_REG, LEDC_LSTIMER0_OVF_INT_CLR); handled = true;  }
    #endif
    if (handled) 
      {     if (pwmPingPongBuf[pwmActiveBuf]) 
             { int16_t sample = pwmPingPongBuf[pwmActiveBuf][pwmReadIdx];
               pwmReadIdx++; 
               uint32_t duty_val = ((uint32_t)(sample + 32768) >> 6) << 4; 
               #if defined(CONFIG_IDF_TARGET_ESP32)
                 REG_WRITE(LEDC_HSCH0_DUTY_REG, duty_val);
                 REG_WRITE(LEDC_HSCH0_CONF1_REG, REG_READ(LEDC_HSCH0_CONF1_REG) | (1U << 31)); 
               #elif defined(CONFIG_IDF_TARGET_ESP32C3)
                 REG_WRITE(LEDC_LSCH0_DUTY_REG, duty_val);
                 REG_WRITE(LEDC_LSCH0_CONF0_REG, REG_READ(LEDC_LSCH0_CONF0_REG) | (1U << 2)); 
               #else 
                 REG_WRITE(LEDC_LSCH0_DUTY_REG, duty_val);
                 REG_WRITE(LEDC_LSCH0_CONF0_REG, REG_READ(LEDC_LSCH0_CONF0_REG) | 0x10); 
               #endif
             }
           if (pwmReadIdx >= pwmBlockSamples) 
            { pwmReadIdx = 0;
              pwmActiveBuf = 1 - pwmActiveBuf;
              BaseType_t awoken = pdFALSE;
              xSemaphoreGiveFromISR(semPWM, &awoken);
              if (awoken == pdTRUE) portYIELD_FROM_ISR(); 
            }
      }
}
static inline void updateAdsrBlock(Voice* vo, int samples, int32_t& startEnv, int32_t& envStep) 
{   startEnv = vo->currEnvVal;
    uint32_t target = vo->currEnvVal;
    uint32_t steps = (uint32_t)samples;
    switch (vo->envState) 
          { case ENV_ATTACK: target += vo->rateAttack * steps;
                             if (target >= ENV_MAX) { target = ENV_MAX; vo->envState = ENV_DECAY; }
                             break;
            case ENV_DECAY:  if (target > vo->levelSustain) target -= vo->rateDecay * steps;
                             if (target <= vo->levelSustain) { target = vo->levelSustain; vo->envState = ENV_SUSTAIN; }
                             break;
            case ENV_SUSTAIN: if (vo->autoRelease) 
                               { if (vo->sustainSamples > steps) vo->sustainSamples -= steps;
                                 else { vo->sustainSamples = 0; vo->envState = ENV_RELEASE; }
                               } break;
            case ENV_RELEASE: if (target > vo->rateRelease * steps) target -= vo->rateRelease * steps;
                              else { target = 0; vo->active = false; vo->envState = ENV_IDLE; } 
                              break;
            default: break;
          }
    envStep = (int32_t)(target - startEnv) >> 9;  // log2(samples==512) = 9
    vo->currEnvVal = target;
}
static void IRAM_ATTR renderBlock(Voice* vo, int32_t* mixBuffer, int samples, int32_t startEnv, int32_t envStep) 
{   SampleData* sData = &registeredSamples[vo->curSampleId];
    uint64_t pos = vo->samplePos16;
    const uint32_t volBase = vo->vol;
    int32_t currentEnv = startEnv;
    for (int i = 0; i < samples; i++) 
        {  uint32_t idx = (uint32_t)(pos >> 16);
           if (idx >= vo->sampleLoopEnd) 
            { if (vo->sampleLoopEnd > vo->sampleLoopStart) 
               { pos = ((uint64_t)vo->sampleLoopStart << 16) | (pos & 0xFFFF);   
                 idx = vo->sampleLoopStart;
               } 
             else 
                 { vo->active = false;
                   vo->envState = ENV_IDLE;
                   break;
                }
            }
        int32_t sampleOut = sData->data[idx];  
        if (idx + 3 < sData->length) 
        {   int32_t y1 = sampleOut, y0 = (idx > 0) ? sData->data[idx - 1] : y1;
	    uint32_t n1 = (idx + 1 < vo->sampleLoopEnd) ? idx + 1 : (vo->sampleLoopEnd > vo->sampleLoopStart ? vo->sampleLoopStart : idx);
	    uint32_t n2 = (n1 + 1 < vo->sampleLoopEnd) ? n1 + 1 : (vo->sampleLoopEnd > vo->sampleLoopStart ? vo->sampleLoopStart : n1);
            sampleOut = cubicInterpolate(y0, y1, sData->data[n1], sData->data[n2], (int32_t)(pos & 0xFFFF));
        }
       // ==================== FILTRO IIR PASO-BAJO ANTIALIASING ====================
       (vo->sampleInc16 > FILTER_THRESHOLD_FIXED) ? (vo->filterPrev = (FILTER_ALPHA * sampleOut + FILTER_BETA * vo->filterPrev) >> 15, sampleOut = vo->filterPrev) : (vo->filterPrev = sampleOut);                        
           
        int32_t finalVol = (currentEnv >> 20) * volBase;
        if (vo->fadeInCounter < vo->fadeInSamples) 
         { uint32_t ramp = vo->fadeInCounter << 4;  
            finalVol = (finalVol * ramp) >> 16;
            vo->fadeInCounter++;
         }
        mixBuffer[i] += (sampleOut * finalVol) >> 16;
        pos += vo->sampleInc16;
        currentEnv += envStep;
    }
    vo->samplePos16 = pos;
}

void IRAM_ATTR render(void* buffer, int samples) 
{   static int32_t mix[1024];
    int activeCount = 0; // Se mantiene int nativo de 32 bits
    memset(mix, 0, samples * sizeof(int32_t));
    for (int v = 0; v < MAX_VOICES; v++) 
        { if (!voices[v].active) continue;
          activeCount++;
          int32_t startEnv, envStep;
          updateAdsrBlock(&voices[v], samples, startEnv, envStep);
          renderBlock(&voices[v], mix, samples, startEnv, envStep);
        }
    //float totalVolume = (activeCount > 1) ? 1.2f * iSqrt((float)activeCount) * (float)_masterVolume : (float)_masterVolume;
    int32_t volFixed;
    if (activeCount > 1) {  volFixed = (int32_t)(614.4f * iSqrt((float)activeCount) * _masterVolume); }
    else { volFixed = _masterVolume << 9; }

    int32_t* buffer32 = (int32_t*)buffer;
    int16_t* buffer16 = (int16_t*)buffer;
    
    for (int i = 0; i < samples; i++) 
        { //int32_t val = constrain((int32_t)((float)mix[i] * totalVolume) >> 9, -32768, 32767); 
            int32_t val = ((mix[i] * volFixed) >> 18); 
            if (val > 32767) val = 32767; else if (val < -32768) val = -32768;
          if (currentMode == MODE_I2S || currentMode == MODE_BT) { buffer32[i] =  (uint32_t)((val & 0xFFFF) | (val << 16)); } 
          else { buffer16[i] = (int16_t)val; } 
        }
    if (currentMode == MODE_PWM)     
       { xSemaphoreTake(semPWM, portMAX_DELAY);         
         memcpy(pwmPingPongBuf[1-pwmActiveBuf], buffer16, samples * sizeof(int16_t)); 
      }
}
// ==================== FUNCIONES BLUETOOTH ====================
int32_t IRAM_ATTR btDataCallback(uint8_t *data, int32_t len) { render(data, len >> 2); return len; }

bool initBluetooth(const char* dev_name) {   
#if defined(CONFIG_IDF_TARGET_ESP32)
    currentMode=MODE_BT;
    printLine("Iniciando Bluetooth A2DP Source...");
    a2dp_source.set_task_core(1);
    a2dp_source.set_task_priority(configMAX_PRIORITIES - 3);
    a2dp_source.set_volume(255);
    a2dp_source.set_data_callback(btDataCallback);
    a2dp_source.start(dev_name); 
    esp_bredr_tx_power_set(ESP_PWR_LVL_N0, ESP_PWR_LVL_P9);
    return true;
#else
    printLine("Bluetooth clasico no soportado");  
    return false;
#endif
}

void audioTask(void* p) 
{   int16_t buf[RENDER_SAMPLES * 2]; 
    for(;;) 
       { render(buf, RENDER_SAMPLES);
         if (currentMode == MODE_I2S) { i2s_channel_write(tx_handle, buf, RENDER_SAMPLES * 2 * sizeof(int16_t),0, portMAX_DELAY);  } 
         else { taskYIELD();}
      }
}
bool initSynth(const char* device="")
{  if (LittleFS.begin()) {  printLine("Almacenamiento inicio Correctamente");  listInstruments(true); infoMemory(); }
   return initBluetooth(device); 
}
bool initSynth(int dataPin,int clkPin=-1,int wsPin=-1 ) 
{   if (clkPin!=-1 && wsPin!=-1) 
     { currentMode=MODE_I2S;
       i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_AUTO, I2S_ROLE_MASTER);
       if (i2s_new_channel(&chan_cfg, &tx_handle, NULL) != ESP_OK) return false;
       i2s_std_config_t std_cfg = {.clk_cfg=I2S_STD_CLK_DEFAULT_CONFIG(_SAMPLERATE),.slot_cfg=I2S_STD_MSB_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,I2S_SLOT_MODE_STEREO),.gpio_cfg={.mclk=(gpio_t)-1,.bclk=(gpio_t)clkPin,.ws=(gpio_t)	wsPin,.dout=(gpio_t)dataPin}};
       if (i2s_channel_init_std_mode(tx_handle, &std_cfg) != ESP_OK || i2s_channel_enable(tx_handle) != ESP_OK) return false;
     }
    else 
     { currentMode=MODE_PWM;
       pwmPingPongBuf[0] = (int16_t*)malloc(pwmBlockSamples * sizeof(int16_t));
       pwmPingPongBuf[1] = (int16_t*)malloc(pwmBlockSamples * sizeof(int16_t));
       pwmActiveBuf = pwmReadIdx = 0;
       ledc_timer_config_t ledc_timer = {.speed_mode=SPEED_MODE,.duty_resolution=LEDC_TIMER_10_BIT,.timer_num=LEDC_TIMER_0,.freq_hz=47962,.clk_cfg=LEDC_USE_APB_CLK};
       ledc_channel_config_t ledc_channel = {.gpio_num=(gpio_t)dataPin,.speed_mode=SPEED_MODE,.channel=LEDC_CHANNEL_0,.intr_type=LEDC_INTR_DISABLE,.timer_sel=LEDC_TIMER_0,.duty=512,.hpoint=0};
       if (ledc_timer_config(&ledc_timer) != ESP_OK || ledc_channel_config(&ledc_channel) != ESP_OK) return false;
       semPWM = xSemaphoreCreateBinary();
       xSemaphoreGive(semPWM); 
       esp_intr_alloc(ETS_LEDC_INTR_SOURCE, ESP_INTR_FLAG_IRAM, ledcISR, 0, 0);
       REG_SPEED;
      }
   if (LittleFS.begin()) {  printLine("Almacenamiento inicio Correctamente");  infoMemory(); }
   xTaskCreatePinnedToCore(audioTask, "SynthTask",4096, NULL, configMAX_PRIORITIES - 1, &_synthTaskHandle, (ESP.getChipCores()>1)?1:0); 
   return true;
}
void pauseSynth() { vTaskSuspend(_synthTaskHandle); }
void resumeSynth() { vTaskResume(_synthTaskHandle); }
