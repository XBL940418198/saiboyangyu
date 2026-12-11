#include "interaction.h"

#include <Arduino.h>
#include <Wire.h>
#include <driver/i2s.h>
#include <cmath>

namespace
{
constexpr int SampleRate = 22050;
constexpr size_t MicBlockSize = 128;
constexpr i2s_port_t MicPort = I2S_NUM_1;
constexpr unsigned CalibrationCount = 24;
// 两级震动判定：轻碰桌面算投喂，明显摇晃才惊鱼。
// 静置时的实测噪声峰值约 0.008g / 0.5deg/s，软阈值取它的七八倍，
// 避免空调、脚步这类轻微振动就把鱼吓跑。
constexpr float MotionAccelSoft = 0.060f;
constexpr float MotionRotationSoft = 20.0f;
constexpr float MotionAccelHard = 0.250f;
constexpr float MotionRotationHard = 80.0f;
constexpr uint32_t MotionQuietMs = 350;
constexpr uint32_t ImuLogIntervalMs = 200;

struct Axes
{
    float x, y, z;
};

AquariumInput input{};
uint8_t imuAddress = 0;
uint32_t lastImuMs = 0;
uint32_t lastMotionMs = 0;
bool hardFired = false;
unsigned calibrationSamples = 0;
Axes restAccel{}, referenceAccel{}, gyroBias{};
bool micReady = false;
uint32_t lastImuLogMs = 0;
float loggedAccelPeakSquared = 0.0f;
float loggedGyroPeakSquared = 0.0f;

float distanceSquared(Axes a, Axes b)
{
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    const float z = a.z - b.z;
    return x * x + y * y + z * z;
}

void averageSample(Axes &average, Axes sample, unsigned count)
{
    average.x += (sample.x - average.x) / count;
    average.y += (sample.y - average.y) / count;
    average.z += (sample.z - average.z) / count;
}

bool readImu(uint8_t address, uint8_t reg, uint8_t *data, size_t size)
{
    Wire.beginTransmission(address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(address, size) != size)
        return false;
    for (size_t i = 0; i < size; ++i)
        data[i] = Wire.read();
    return true;
}

bool writeImu(uint8_t address, uint8_t reg, uint8_t value)
{
    Wire.beginTransmission(address);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

void startImu()
{
    if (!Wire.begin(17, 18, 400000))
        return;
    Wire.setTimeOut(5);
    const uint8_t addresses[] = {0x6a, 0x6b};
    for (uint8_t address : addresses)
    {
        uint8_t id = 0;
        if (!readImu(address, 0x00, &id, 1) || id != 0x05)
            continue;

        // QMI8658: enable address increment, ±4g and ±512°/s at 125 Hz.
        if (writeImu(address, 0x08, 0x00) && writeImu(address, 0x02, 0x60) &&
            writeImu(address, 0x03, 0x16) && writeImu(address, 0x04, 0x46) &&
            writeImu(address, 0x08, 0x03))
        {
            imuAddress = address;
            return;
        }
    }
}

int16_t readAxis(const uint8_t *bytes)
{
    return static_cast<int16_t>(bytes[0] | (bytes[1] << 8));
}

float tiltCurrent(float tilt)
{
    const float magnitude = fabsf(tilt);
    return magnitude > 0.065f ? copysignf(fminf((magnitude - 0.065f) / 0.29f, 1.0f), tilt) : 0.0f;
}

void printImuSample(uint32_t now, Axes accel, Axes gyro, float accelChange, float rotation)
{
    const bool calibrated = calibrationSamples == CalibrationCount;
    if (calibrated)
    {
        loggedAccelPeakSquared = fmaxf(loggedAccelPeakSquared, accelChange);
        loggedGyroPeakSquared = fmaxf(loggedGyroPeakSquared, rotation);
    }
    if (now - lastImuLogMs < ImuLogIntervalMs)
        return;
    lastImuLogMs = now;
    Serial.printf("[IMU] t=%lums accXYZ=(%+.3f,%+.3f,%+.3f)g gyroXYZ=(%+.2f,%+.2f,%+.2f)deg/s "
                  "deltaPeak=%.3fg gyroPeak=%.2fdeg/s cal=%u/%u moving=%u\n",
                  static_cast<unsigned long>(now), accel.x, accel.y, accel.z, gyro.x, gyro.y, gyro.z,
                  sqrtf(loggedAccelPeakSquared), sqrtf(loggedGyroPeakSquared),
                  calibrationSamples, CalibrationCount, static_cast<unsigned>(input.moving));
    loggedAccelPeakSquared = loggedGyroPeakSquared = 0.0f;
}

void pollImu(uint32_t now)
{
    if (!imuAddress)
    {
        if (now - lastImuLogMs >= 1000)
        {
            lastImuLogMs = now;
            Serial.println("[IMU] QMI8658 unavailable");
        }
        return;
    }
    if (now - lastImuMs < 10)
        return;
    lastImuMs = now;
    uint8_t data[12];
    if (!readImu(imuAddress, 0x35, data, sizeof(data)))
    {
        if (now - lastImuLogMs >= ImuLogIntervalMs)
        {
            lastImuLogMs = now;
            Serial.println("[IMU] QMI8658 sample read failed");
        }
        input.currentX *= 0.85f;
        input.currentY *= 0.85f;
        return;
    }

    const Axes accel = {readAxis(data) / 8192.0f, readAxis(data + 2) / 8192.0f,
                        readAxis(data + 4) / 8192.0f};
    const Axes gyro = {readAxis(data + 6) / 64.0f, readAxis(data + 8) / 64.0f,
                       readAxis(data + 10) / 64.0f};
    const float accelMagnitudeDelta = fabsf(sqrtf(distanceSquared(accel, {})) - 1.0f);
    if (calibrationSamples < CalibrationCount)
    {
        if (accelMagnitudeDelta < 0.16f && distanceSquared(gyro, {}) < 18.0f * 18.0f)
        {
            ++calibrationSamples;
            averageSample(restAccel, accel, calibrationSamples);
            averageSample(gyroBias, gyro, calibrationSamples);
            referenceAccel = restAccel;
        }
        printImuSample(now, accel, gyro, 0.0f, 0.0f);
        return;
    }

    // Compare all three axes against a retained reference. Slow tilt changes
    // the direction of gravity even when its magnitude is still close to 1g.
    const float accelChange = distanceSquared(accel, referenceAccel);
    const float rotation = distanceSquared(gyro, gyroBias);
    const float accelMagnitude = sqrtf(accelChange);
    const float rotationMagnitude = sqrtf(rotation);
    const bool hard = accelMagnitude >= MotionAccelHard || rotationMagnitude >= MotionRotationHard;
    const bool soft = accelMagnitude >= MotionAccelSoft || rotationMagnitude >= MotionRotationSoft;

    if (hard || soft)
    {
        lastMotionMs = now;
        referenceAccel = accel;
        if (hard && !hardFired)
        {
            // 明显摇晃：惊鱼，取消当次投喂。
            hardFired = true;
            input.shake = true;
            input.feed = false;
            Serial.printf("[ACTION] shake delta=%.3fg gyro=%.1fdeg/s\n", accelMagnitude,
                          rotationMagnitude);
        }
        else if (!hard && !input.moving && !hardFired)
        {
            // 轻碰桌面：当成投喂。同一次晃动只触发一次。
            input.feed = true;
            Serial.printf("[ACTION] tap delta=%.3fg gyro=%.1fdeg/s\n", accelMagnitude,
                          rotationMagnitude);
        }
        input.moving = true;
    }
    else if (accelMagnitudeDelta < 0.13f)
    {
        input.currentX += 0.16f * (tiltCurrent(accel.x - restAccel.x) - input.currentX);
        input.currentY += 0.16f * (tiltCurrent(restAccel.y - accel.y) - input.currentY);
    }
    printImuSample(now, accel, gyro, accelChange, rotation);
}

void startMic()
{
    i2s_config_t config{};
    config.mode = static_cast<i2s_mode_t>(I2S_MODE_MASTER | I2S_MODE_RX);
    config.sample_rate = SampleRate;
    config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    config.channel_format = I2S_CHANNEL_FMT_ONLY_LEFT;
    config.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    config.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    config.dma_buf_count = 8;
    config.dma_buf_len = MicBlockSize;
    i2s_pin_config_t pins{};
    pins.mck_io_num = -1;
    pins.bck_io_num = 21;
    pins.ws_io_num = 47;
    pins.data_out_num = -1;
    pins.data_in_num = 48;
    if (i2s_driver_install(MicPort, &config, 0, nullptr) != ESP_OK)
        return;

    micReady = i2s_set_pin(MicPort, &pins) == ESP_OK;
    if (!micReady)
        i2s_driver_uninstall(MicPort);
}

struct SoundTrigger
{
    uint32_t sampleClock = 0;
    uint32_t lastFeed = 0;
    int32_t previous = 0;
    float noise = 14;
    bool quiet = true;

    bool scan(const int32_t *raw, size_t size, bool handling)
    {
        uint32_t sum = 0, peak = 0;
        for (size_t i = 0; i < size; ++i)
        {
            const int32_t value = raw[i] >> 16;
            const uint32_t amplitude = abs(value - previous);
            previous = value;
            sum += amplitude;
            peak = max(peak, amplitude);
        }
        const float mean = static_cast<float>(sum) / size;
        sampleClock += size;
        // A snap can be brief enough to have a low average over the block.
        const bool transient = peak > fmaxf(105.0f, noise * 6.5f) &&
                               mean > fmaxf(4.0f, noise * 1.3f) && peak > mean * 2.8f;
        const bool onset = transient && quiet;
        quiet = mean < fmaxf(7.0f, noise * 1.45f) && !transient;
        if (!transient)
            noise += (mean - noise) * (mean < noise ? 0.028f : 0.007f);
        if (!onset || handling || (lastFeed && sampleClock - lastFeed < SampleRate * 23 / 10))
            return false;
        lastFeed = sampleClock;
        Serial.printf("[ACTION] clap/snap detected peak=%u noise=%.1f\n",
                      static_cast<unsigned>(peak), noise);
        return true;
    }
};
SoundTrigger soundTrigger;

void pollMic(uint32_t now)
{
    if (!micReady)
        return;
    int32_t block[MicBlockSize];
    for (int read = 0; read < 8; ++read)
    {
        size_t bytesRead = 0;
        if (i2s_read(MicPort, block, sizeof(block), &bytesRead, 0) != ESP_OK ||
            bytesRead < sizeof(block[0]))
            break;
        if (soundTrigger.scan(block, bytesRead / sizeof(block[0]), input.moving || input.shake))
            input.feed = true;
    }
}
} // namespace

void startInteraction()
{
    startImu();
    startMic();
}

void pollInteraction()
{
    const uint32_t now = millis();
    pollImu(now);
    if (input.moving && now - lastMotionMs >= MotionQuietMs)
    {
        input.moving = false;
        hardFired = false; // 这次晃动结束，下一次重新判定轻/重
    }
    pollMic(now);
}

AquariumInput takeAquariumInput()
{
    const AquariumInput result = input;
    input.feed = false;
    input.shake = false;
    return result;
}

void logAquariumEvent(const char *action, unsigned count)
{
    Serial.printf("[FISH] %s count=%u\n", action, count);
}
