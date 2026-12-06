
// File: main.cpp
// Project: SENG3030 Assignment 4 (Acquisition Device)
// Programmer: Toro-Abasi Udo, Nathanael A. Tsyaem
// First Version: November 6, 2026
// Description: This file contains the main program for the acquisition
//              device. It reads environmental, motion, battery, button,
//              and microphone data from the M5Stick-C and publishes
//              the readings to an MQTT broker.

#include <M5Unified.h>
#include <M5UnitENV.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <stdio.h>
#include <stdlib.h>
#include <atomic>
#include "config.h"
#include "mqtt_ca.h"
#include <time.h>
#include <cstring>

// Define I2C pins for the external environmental sensors.
#define EXT_SDA 32
#define EXT_SCL 33

// Environmental sensor objects.
SHT3X sht3x;
QMP6988 qmp;

// Secure Wi-Fi client and MQTT communication object.
WiFiClientSecure secureClient;
PubSubClient mqtt(secureClient);

// Sensor initialization status.
bool shtOK = false;
bool qmpOK = false;
bool micOK = false;

//controls sensor data transmision
bool sendingData = true;

// Timing variables for connection attempts and sensor sampling.
unsigned long lastWifiAttempt = 0;
unsigned long lastMqttAttempt = 0;
unsigned long lastSample = 0;

// Button press counters.
unsigned long buttonACount = 0;
unsigned long buttonBCount = 0;


// Sampling and reconnection intervals in milliseconds.
const unsigned long SAMPLE_MS = 1000;
const unsigned long RETRY_MS = 5000;

// Base MQTT topic used when publishing sensor readings.
const String baseTopic = String("SENG3030/")
+ MQTT_CLASS_DAY
+ "/"
+ MQTT_USERNAME
+ "/";


// FUNCTION      : publishNumber
// DESCRIPTION   : Publishes a floating-point value to an MQTT topic.
//                 The value is formatted to two decimal places and
//                 published as a retained message.
// PARAMETERS    : const char* suffix - MQTT topic suffix.
//                 float value - Floating-point value to publish.
// RETURNS       : bool - True if the MQTT client accepted the publish.
bool publishNumber(const char* suffix, float value)
{
    // Do not attempt publishing without an MQTT connection.
    if (!mqtt.connected())
    {
        return false;
    }

    char numberText[40];

    // Convert the numeric reading to text.
    snprintf(
        numberText,
        sizeof(numberText),
        "%.2f",
        value
    );

    // Construct the complete MQTT topic.
    String topic = baseTopic + suffix;

    // Retain the latest published value on the broker.
    return mqtt.publish(
        topic.c_str(),
        numberText,
        true
    );
}


bool publishAudioMetadata(size_t byteCount)
{
    if (!mqtt.connected())
    {
        return false;
    }
    String topic = baseTopic + "mic/meta";
    char message[40];
    snprintf(
        message,
        sizeof(message),
        "numbytes: %u",
        (unsigned)byteCount
    );
    Serial.print("Audio metadata topic: ");
    Serial.println(topic);
    Serial.print("Audio metadata message: ");
    Serial.println(message);
    return mqtt.publish(
        topic.c_str(),
        message,
        false
    );
}



// FUNCTION      : publishWhole
// DESCRIPTION   : Publishes an unsigned integer value to an MQTT topic.
//                 The value is converted to text before publishing.
// PARAMETERS    : const char* suffix - MQTT topic suffix.
//                 unsigned long value - Integer value to publish.
// RETURNS       : bool - True if the MQTT client accepted the publish.
bool publishWhole(const char* suffix, unsigned long value)
{
    if (!mqtt.connected())
    {
        return false;
    }

    char numberText[24];

    // Convert the integer to a character string.
    snprintf(
        numberText,
        sizeof(numberText),
        "%lu",
        value
    );

    String topic = baseTopic + suffix;

    return mqtt.publish(
        topic.c_str(),
        numberText,
        true
    );
}


// FUNCTION      : ensureWifi
// DESCRIPTION   : Checks the Wi-Fi connection and attempts to reconnect
//                 when disconnected. A retry interval prevents repeated
//                 connection attempts within a short period.
// PARAMETERS    : unsigned long now - Current time in milliseconds.
// RETURNS       : void
void ensureWifi(unsigned long now)
{
    // Exit if Wi-Fi is already connected.
    if (WiFi.status() == WL_CONNECTED)
    {
        return;
    }

    // Wait until the retry interval has elapsed.
    if (lastWifiAttempt != 0 &&
        now - lastWifiAttempt < RETRY_MS)
    {
        return;
    }

    // Record the time of the connection attempt.
    lastWifiAttempt = now;

    Serial.println("Connecting/reconnecting Wi-Fi...");

    // Disconnect any previous connection.
    WiFi.disconnect();

    // Attempt to connect using the configured credentials.
    WiFi.begin(
        WIFI_SSID,
        WIFI_PASSWORD
    );
}


// FUNCTION      : ensureMqtt
// DESCRIPTION   : Maintains the MQTT connection. It checks Wi-Fi and
//                 system time before attempting a secure connection.
//                 Connection attempts are limited by a retry interval.
// PARAMETERS    : unsigned long now - Current time in milliseconds.
// RETURNS       : void
void ensureMqtt(unsigned long now)
{
    // MQTT requires an active Wi-Fi connection.
    if (WiFi.status() != WL_CONNECTED)
    {
        return;
    }

    // Wait until the clock is synchronized for TLS verification.
    if (time(nullptr) < 1700000000)
    {
        return;
    }

    // Exit if Wi-Fi is unavailable or MQTT is already connected.
    if (WiFi.status() != WL_CONNECTED || mqtt.connected())
    {
        return;
    }

    // Avoid attempting reconnection too frequently.
    if (lastMqttAttempt != 0 &&
        now - lastMqttAttempt < RETRY_MS)
    {
        return;
    }

    lastMqttAttempt = now;

    // Generate a client identifier using the device MAC address.
    String clientId = String("seng3030-acq-")
        + WiFi.macAddress();

    Serial.println("Connecting MQTT...");

    // Attempt to authenticate with the MQTT broker.
    if (mqtt.connect(
        clientId.c_str(),
        MQTT_USERNAME,
        MQTT_PASSWORD
    ))
    {
        Serial.println("MQTT CONNECTED");

        // Create a topic indicating that the device is online.
        String helloTopic = baseTopic + "hello";

        // Publish the online message as a retained MQTT message.
        mqtt.publish(
            helloTopic.c_str(),
            "Acquisition device online",
            true
        );
    }
    else
    {
        // Report the MQTT connection error.
        Serial.print("MQTT failed, code=");

        Serial.println(mqtt.state());
    }
}


// Audio recording settings.
static constexpr size_t AUDIO_SAMPLE_COUNT = 8000;
static constexpr uint32_t AUDIO_SAMPLE_RATE = 16000;
static constexpr size_t AUDIO_CHUNK_BYTES = 512;
// Stores half a second of recorded audio.
static int16_t micSamples[AUDIO_SAMPLE_COUNT] = {};

// Atomic flag used to communicate recording completion.
static std::atomic<bool> micSamplesReady{ false };

// Indicates whether a microphone recording is in progress.
static bool micPending = false;

// Stores the most recently calculated microphone peak amplitude.
static float latestMicPeak = -1;


// FUNCTION      : onMicBufferFinished
// DESCRIPTION   : Callback executed when the microphone recording
//                 buffer has been released. It marks the samples as
//                 ready when the expected buffer has completed.
// PARAMETERS    : void* - Unused callback parameter.
//                 void* data - Pointer to recorded samples.
//                 size_t count - Number of recorded samples.
// RETURNS       : void
void onMicBufferFinished(void*, void* data, size_t count)
{
    // Verify the buffer address and expected sample count.
    if (data == micSamples && count == AUDIO_SAMPLE_COUNT)
    {
        micSamplesReady.store(
            true,
            std::memory_order_release
        );
    }
}


// FUNCTION      : readMicPeak
// DESCRIPTION   : Processes completed microphone samples to determine
//                 the highest absolute amplitude. It also schedules
//                 another recording without using delay().
// PARAMETERS    : None
// RETURNS       : float - Latest peak amplitude, or -1 if unavailable.
float readMicPeak()
{
    // Return an invalid reading if the microphone is unavailable.
    if (!micOK)
    {
        return -1;
    }

    // Process samples only after recording has completed.
    if (micSamplesReady.exchange(
        false,
        std::memory_order_acquire
    ))
    {
        micPending = false;

        int32_t peak = 0;

        // Examine every recorded microphone sample.
        for (size_t i = 0; i < 240; ++i)
        {
            int32_t sample = micSamples[i];

            // Convert negative amplitudes to positive magnitudes.
            if (sample < 0)
            {
                sample = -sample;
            }

            // Keep track of the highest amplitude.
            if (sample > peak)
            {
                peak = sample;
            }
        }

        latestMicPeak = float(peak);
    }

    // Start another recording when no recording is pending.
    if (!micPending &&
        M5.Mic.record(micSamples, 240, 16000))
    {
        micPending = true;
    }

    return latestMicPeak;
}


// FUNCTION      : publishReadings
// DESCRIPTION   : Collects available environmental, motion, battery,
//                 button, and microphone readings. Each reading is
//                 published to its corresponding MQTT topic.
//                 The function also reports publication statistics.
// PARAMETERS    : None
// RETURNS       : void
void publishReadings()
{
    // Update the environmental sensors.
    bool haveSht = shtOK && sht3x.update();

    bool haveQmp = qmpOK && qmp.update();

    // Update the internal motion sensor.
    bool haveImu = M5.Imu.update();

    // Track successful and attempted MQTT publications.
    unsigned int sent = 0;
    unsigned int attempted = 0;

    // Publish temperature and humidity from the SHT3X sensor.
    if (haveSht)
    {
        sent += publishNumber(
            "sht30/temperature",
            sht3x.cTemp
        );
        ++attempted;

        sent += publishNumber(
            "sht30/humidity",
            sht3x.humidity
        );
        ++attempted;
    }

    // Publish temperature, pressure, and altitude.
    if (haveQmp)
    {
        sent += publishNumber(
            "qmp/temperature",
            qmp.cTemp
        );
        ++attempted;

        sent += publishNumber(
            "qmp/pressure",
            qmp.pressure
        );
        ++attempted;

        sent += publishNumber(
            "qmp/altitude",
            qmp.altitude
        );
        ++attempted;
    }

    // Publish accelerometer and gyroscope measurements.
    if (haveImu)
    {
        auto imu = M5.Imu.getImuData();

        // Accelerometer X-axis.
        sent += publishNumber(
            "imu/accel_x",
            imu.accel.x
        );
        ++attempted;

        // Accelerometer Y-axis.
        sent += publishNumber(
            "imu/accel_y",
            imu.accel.y
        );
        ++attempted;

        // Accelerometer Z-axis.
        sent += publishNumber(
            "imu/accel_z",
            imu.accel.z
        );
        ++attempted;

        // Gyroscope X-axis.
        sent += publishNumber(
            "imu/gyro_x",
            imu.gyro.x
        );
        ++attempted;

        // Gyroscope Y-axis.
        sent += publishNumber(
            "imu/gyro_y",
            imu.gyro.y
        );
        ++attempted;

        // Gyroscope Z-axis.
        sent += publishNumber(
            "imu/gyro_z",
            imu.gyro.z
        );
        ++attempted;
    }

    // Publish battery voltage in millivolts.
    sent += publishWhole(
        "battery/mv",
        M5.Power.getBatteryVoltage()
    );
    ++attempted;

    // Publish battery charge percentage.
    sent += publishNumber(
        "battery/percent",
        M5.Power.getBatteryLevel()
    );
    ++attempted;

    // Publish Button A press count.
    sent += publishWhole(
        "buttons/a_count",
        buttonACount
    );
    ++attempted;

    // Publish Button B press count.
    sent += publishWhole(
        "buttons/b_count",
        buttonBCount
    );
    ++attempted;

    // Publish device uptime in milliseconds.
    sent += publishWhole(
        "uptime_ms",
        millis()
    );
    ++attempted;

    // Report the number of accepted MQTT publications.
    
    Serial.printf(
        "Report: MQTT %u/%u topics; SHT %s; QMP %s\n",
        sent,
        attempted,
        haveSht ? "OK" : "WAIT",
        haveQmp ? "OK" : "WAIT"
    );

}


// FUNCTION      : setup
// DESCRIPTION   : Initializes the M5Stick-C, environmental sensors,
//                 microphone, display, Wi-Fi, and MQTT configuration.
//                 It also configures time synchronization for TLS.
// PARAMETERS    : None
// RETURNS       : void
void setup()
{
    // Obtain the default device configuration.
    auto cfg = M5.config();

    // Initialize the M5 device.
    M5.begin(cfg);

    // Initialize serial communication.
    Serial.begin(115200);

    // Configure the acquisition device display.
    M5.Display.setRotation(1);

    M5.Display.setTextSize(2);

    M5.Display.fillScreen(TFT_BLACK);

    M5.Display.setCursor(0, 0);

    M5.Display.println("Acquisition");

    M5.Display.println("Initializing...");

    // Initialize the pressure sensor using the external I2C pins.
    qmpOK = qmp.begin(
        &Wire,
        QMP6988_SLAVE_ADDRESS_L,
        EXT_SDA,
        EXT_SCL,
        400000U
    );

    // Initialize the temperature and humidity sensor.
    shtOK = sht3x.begin(
        &Wire,
        SHT3X_I2C_ADDR,
        EXT_SDA,
        EXT_SCL,
        400000U
    );

    // Report environmental sensor initialization results.
    Serial.printf(
        "QMP=%d SHT=%d\n",
        qmpOK,
        shtOK
    );

    // Disable the speaker before initializing the microphone.
    M5.Speaker.end();

    // Register the microphone recording completion callback.
    M5.Mic.setBufferReleaseCallback(
        nullptr,
        onMicBufferFinished
    );

    // Initialize the microphone.
    micOK = M5.Mic.begin();

    Serial.printf(
        "Microphone=%d\n",
        micOK
    );

    // Configure Wi-Fi in station mode.
    WiFi.mode(WIFI_STA);

    // Configure the trusted certificate for secure MQTT.
    secureClient.setCACert(MQTT_CA_CERT);

    // Set the MQTT broker address and port.
    mqtt.setServer(
        MQTT_BROKER,
        MQTT_PORT
    );

    // Configure MQTT connection settings.
    mqtt.setKeepAlive(60);

    mqtt.setSocketTimeout(3);

    mqtt.setBufferSize(1024);

    // Initialize the sensor sampling timer.
    lastSample = millis();

    // Begin connecting to Wi-Fi.
    ensureWifi(millis());

    // Synchronize the device clock for TLS certificate verification.
    configTime(
        0,
        0,
        "pool.ntp.org",
        "time.nist.gov"
    );
}


// FUNCTION      : loop
// DESCRIPTION   : Continuously updates the device, counts button
//                 presses, maintains Wi-Fi and MQTT connections,
//                 and publishes sensor readings every second.
//                 Timing is managed using millis() without delay().
// PARAMETERS    : None
// RETURNS       : void
void loop()
{
    // Update device state and button information.
    M5.update();

    if (M5.BtnA.wasClicked())
    {
        if (!micOK)
        {
            Serial.println("Audio: microphone unavailable");
        }
        else if (!micPending)
        {
            micSamplesReady.store(false, std::memory_order_release);

            if (M5.Mic.record(
                    micSamples,
                    AUDIO_SAMPLE_COUNT,
                    AUDIO_SAMPLE_RATE))
            {
                micPending = true;
                Serial.println("Audio: recording started");
            }
            else
            {
                Serial.println("Audio: recording failed");
            }
        }
    }

    // Check whether recording has finished.
    if (micPending &&
        micSamplesReady.exchange(false, std::memory_order_acquire))
    {
        micPending = false;
        if (publishAudioMetadata(sizeof(micSamples)))
            {
                Serial.println("Audio metadata published");
            }
            else
            {
                Serial.println("Audio metadata failed");
            }
        Serial.printf(
            "Audio: ready (%u samples, %u bytes)\n",
            (unsigned)AUDIO_SAMPLE_COUNT,
            (unsigned)sizeof(micSamples)
        );
        size_t totalBytes = sizeof(micSamples);
        size_t totalChunks =
            (totalBytes + AUDIO_CHUNK_BYTES - 1) / AUDIO_CHUNK_BYTES;
        Serial.printf(
            "Audio: %u chunks needed\n",
            (unsigned)totalChunks
        );

        for (size_t i = 0; i < totalChunks; i++)
        {
            size_t startByte = i * AUDIO_CHUNK_BYTES;
            size_t chunkBytes = totalBytes - startByte;

            if (chunkBytes > AUDIO_CHUNK_BYTES)
            {
                chunkBytes = AUDIO_CHUNK_BYTES;
            }
            // stores the chunk number using two bytes.
            uint8_t chunkLow = i & 0xFF;
            uint8_t chunkHigh = (i >> 8) & 0xFF;

            Serial.printf(
                "Chunk %u number bytes: %u %u\n",
                (unsigned)i,
                chunkLow,
                chunkHigh
            );

            Serial.printf(
                "Chunk %u: starts at %u, contains %u bytes\n",
                (unsigned)i,
                (unsigned)startByte,
                (unsigned)chunkBytes
            );
        }
        static uint32_t recordingId = 0;
        recordingId++;
        uint8_t header[8] = {0};
        for (int i = 0; i < 4; i++)
        {
            header[i] = (recordingId >> (8 * i)) & 0xFF;
        }
        header[4] = 0;
        header[5] = 0;
        header[6] = totalChunks & 0xFF;
        header[7] = (totalChunks >> 8) & 0xFF;
        Serial.printf(
            "Chunk header: %u %u %u %u\n",
            header[4], header[5], header[6], header[7]
        );
        Serial.printf(
            "Header ID bytes: %u %u %u %u\n",
            header[0], header[1], header[2], header[3]
        );

        Serial.printf(
            "Audio: recording ID = %lu\n",
              (unsigned long)recordingId);

        uint8_t packet[8 + AUDIO_CHUNK_BYTES];

        memcpy(packet, header, 8);
        memcpy(
            packet + 8,
            reinterpret_cast<const uint8_t*>(micSamples),
            AUDIO_CHUNK_BYTES
        );      
        Serial.printf(
            "Audio packet prepared: %u bytes\n",
            (unsigned)sizeof(packet)
        );
        String audioTopic = baseTopic + "mic/bytes";
        bool published = false;
        if (sendingData && mqtt.connected())
        { 
            published = mqtt.publish(
                audioTopic.c_str(),
                packet,
                sizeof(packet),
                false
            );
        }
        if (published)
        {
            Serial.println("Audio: first chunk published");
        }
        else
        {
            Serial.println("Audio: irst chunk not published");
        }
    }

    // Turn sensor sending ON or OFF.
    if (M5.BtnPWR.wasClicked())
    {
        sendingData = !sendingData;

        if (sendingData)
        {
            Serial.println("Sensor sending ON");
        }
        else
        {
            Serial.println("Sensor sending OFF");
        }
    }

    // Get the current device uptime in milliseconds.
    unsigned long now = millis();

    // Store the time of the previous debug message.
    static unsigned long lastDebug = 0;

    // Print connection information every five seconds.
    if (now - lastDebug >= 5000)
    {
        lastDebug = now;

        Serial.printf(
            "DEBUG: WiFi=%d, MQTT=%d, Clock=%ld\n",
            WiFi.status(),
            mqtt.connected(),
            (long)time(nullptr)
        );
    }

    // Increment the Button A counter when pressed.
    if (M5.BtnA.wasPressed())
    {
        ++buttonACount;
    }

    // Increment the Button B counter when pressed.
    if (M5.BtnB.wasPressed())
    {
        ++buttonBCount;
    }

    // Maintain Wi-Fi connectivity.
    ensureWifi(now);

    // Maintain MQTT broker connectivity.
    ensureMqtt(now);

    // Process MQTT communication when connected.
    if (mqtt.connected())
    {
        mqtt.loop();
    }

    // Collect and publish sensor data every second.
    if (now - lastSample >= SAMPLE_MS)
    {
        lastSample = now;

        // Only publish when sending is enabled.
        if (sendingData)
        {
            publishReadings();
        }

        // Set the screen background colour.
        if (sendingData)
        {
            M5.Display.fillScreen(TFT_GREEN);
        }
        else
        {
            M5.Display.fillScreen(TFT_BLUE);
        }

        // Display text in black.
        M5.Display.setTextColor(TFT_BLACK);
        M5.Display.setCursor(0, 0);

        M5.Display.println("ACQUISITION");

        M5.Display.printf(
            "WiFi: %s\n",
            WiFi.status() == WL_CONNECTED ? "OK" : "OFF"
        );

        M5.Display.printf(
            "MQTT: %s\n",
            mqtt.connected() ? "OK" : "OFF"
        );

        if (sendingData)
        {
            M5.Display.println("Sending ON");
        }
        else
        {
            M5.Display.println("Sending OFF");
        }
    }

}
