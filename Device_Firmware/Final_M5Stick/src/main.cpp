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
#include <vector>
#include <cmath>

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

// Configurable control panel identity.
#ifndef MQTT_CONTROLLER_USERNAME
#define MQTT_CONTROLLER_USERNAME "tudo1418"
#endif

// Maximum number of active subscription filters.
const size_t MAX_SUBSCRIPTIONS = 24;

// Stores dynamically requested MQTT subscriptions.
std::vector<String> activeSubscriptions;

// Stores the currently displayed MQTT topic and value.
String displayedTopic = "";
String displayedValue = "";

// Controls whether the display is locked to a topic.
bool displayLocked = false;
bool displayDirty = true;

// FUNCTION      : commandTopic
// DESCRIPTION   : Constructs the MQTT command topic for
//                 the current device.
// PARAMETERS    : const char* action - subscribe or unsubscribe.
// RETURNS       : String - Complete MQTT command topic.

String commandTopic(const char* action)
{
    String topic = String("SENG3030/")
        + MQTT_CLASS_DAY
        + "/"
        + MQTT_CONTROLLER_USERNAME
        + "/"
        + MQTT_USERNAME
        + "/"
        + action;

    return topic;
}

// FUNCTION      : validTopicFilter
// DESCRIPTION   : Validates MQTT subscription filters.
// PARAMETERS    : const String& topic - Requested filter.
// RETURNS       : bool

bool validTopicFilter(const String& topic)
{
    if (!topic.startsWith("SENG3030/") ||
        topic.length() > 240 ||
        topic.endsWith("/subscribe") ||
        topic.endsWith("/unsubscribe"))
    {
        return false;
    }

    for (size_t i = 0; i < topic.length(); i++)
    {
        char ch = topic[i];

        if (ch < 32 || ch == 127)
        {
            return false;
        }

        if (ch == '#' &&
            ((i > 0 && topic[i - 1] != '/') ||
             i + 1 != topic.length()))
        {
            return false;
        }

        if (ch == '+' &&
            ((i > 0 && topic[i - 1] != '/') ||
             (i + 1 < topic.length() &&
              topic[i + 1] != '/')))
        {
            return false;
        }
    }

    return true;
}


// FUNCTION      : subscribeToTopic
// DESCRIPTION   : Subscribes to a requested MQTT topic.
// PARAMETERS    : const String& topic - Requested filter.
// RETURNS       : void

void subscribeToTopic(const String& topic)
{
    for (const String& existing : activeSubscriptions)
    {
        if (existing == topic)
        {
            return;
        }
    }

    if (activeSubscriptions.size() >= MAX_SUBSCRIPTIONS)
    {
        Serial.println("Subscription limit reached");
        return;
    }

    if (mqtt.subscribe(topic.c_str()))
    {
        activeSubscriptions.push_back(topic);

        Serial.print("Subscription requested: ");
        Serial.println(topic);
    }
    else
    {
        Serial.println("Subscription failed");
    }
}


// FUNCTION      : unsubscribeFromTopic
// DESCRIPTION   : Removes an active MQTT subscription.
// PARAMETERS    : const String& topic - Requested filter.
// RETURNS       : void

void unsubscribeFromTopic(const String& topic)
{
    for (std::vector<String>::iterator it =
         activeSubscriptions.begin();
         it != activeSubscriptions.end(); ++it)
    {
        if (*it == topic)
        {
            if (mqtt.unsubscribe(topic.c_str()))
            {
                activeSubscriptions.erase(it);

                displayLocked = false;
                displayedTopic = "";
                displayedValue = "";
                displayDirty = true;

                Serial.print("Unsubscribe requested: ");
                Serial.println(topic);
            }

            return;
        }
    }
}


// FUNCTION      : restoreSubscriptions
// DESCRIPTION   : Restores MQTT subscriptions after
//                 connecting or reconnecting.
// PARAMETERS    : None
// RETURNS       : void

void restoreSubscriptions()
{
    mqtt.subscribe(commandTopic("subscribe").c_str());
    mqtt.subscribe(commandTopic("unsubscribe").c_str());

    for (const String& topic : activeSubscriptions)
    {
        mqtt.subscribe(topic.c_str());
    }

    Serial.println("Subscription requests restored");
}


// FUNCTION      : onMqttMessage
// DESCRIPTION   : Processes incoming MQTT commands
//                 and sensor readings.
// PARAMETERS    : topic, payload, length
// RETURNS       : void

void onMqttMessage(char* topic, byte* payload,
                   unsigned int length)
{
    String receivedTopic = String(topic);

    // Binary audio will be handled separately.
    if (receivedTopic.endsWith("/mic/bytes"))
    {
        return;
    }

    bool isCommand =
        receivedTopic == commandTopic("subscribe") ||
        receivedTopic == commandTopic("unsubscribe");

    if (isCommand && (length == 0 || length > 240))
    {
        return;
    }

    String message = "";
    unsigned int limit = isCommand ? length : min(length, 96U);

    for (unsigned int i = 0; i < limit; i++)
    {
        if (isCommand && (payload[i] < 32 || payload[i] == 127))
        {
            return;
        }

        message += (char)payload[i];
    }

    if (isCommand)
    {
        if (!validTopicFilter(message))
        {
            Serial.println("Invalid topic filter");
            return;
        }

        if (receivedTopic == commandTopic("subscribe"))
        {
            subscribeToTopic(message);
        }
        else
        {
            unsubscribeFromTopic(message);
        }

        return;
    }

    if (receivedTopic.endsWith("/subscribe") ||
        receivedTopic.endsWith("/unsubscribe"))
    {
        return;
    }

    // Lock the screen to the first received topic.
    if (!displayLocked || displayedTopic == receivedTopic)
    {
        displayedTopic = receivedTopic;
        displayedValue = message;

        displayLocked = true;
        displayDirty = true;

        Serial.println(displayedTopic);
        Serial.println(displayedValue);
    }
}


// FUNCTION      : renderDisplay
// DESCRIPTION   : Displays transmission status and the
//                 currently selected MQTT measurement.
// PARAMETERS    : None
// RETURNS       : void

void renderDisplay()
{
    static bool previousSending = !sendingData;
    static bool previousConnected = false;

    bool connected = mqtt.connected();

    if (!displayDirty &&
        previousSending == sendingData &&
        previousConnected == connected)
    {
        return;
    }

    previousSending = sendingData;
    previousConnected = connected;
    displayDirty = false;

    // Set background according to transmission status.
    M5.Display.fillScreen(
        sendingData ? TFT_GREEN : TFT_BLUE
    );

    M5.Display.setTextColor(
        sendingData ? TFT_BLACK : TFT_WHITE
    );

    M5.Display.setTextWrap(false);

    // Display transmission and connection status.
    M5.Display.setTextSize(1);
    M5.Display.setCursor(4, 4);

    M5.Display.printf(
        "SEND: %s | MQTT: %s",
        sendingData ? "ON" : "OFF",
        connected ? "OK" : "OFF"
    );

    if (!displayLocked)
    {
        M5.Display.setCursor(4, 28);
        M5.Display.println("Waiting for data...");

        M5.Display.setCursor(4, 44);
        M5.Display.println("Select topic on PC");

        return;
    }

    // Extract the sender and measurement from the topic.
    int first = displayedTopic.indexOf('/');
    int second = displayedTopic.indexOf('/', first + 1);
    int third = displayedTopic.indexOf('/', second + 1);

    String sender = third < 0
        ? displayedTopic
        : displayedTopic.substring(second + 1, third);
    String measurement = third < 0
        ? ""
        : displayedTopic.substring(third + 1);

    M5.Display.setCursor(4, 18);
    M5.Display.println(sender);

    M5.Display.setCursor(4, 30);
    M5.Display.println(measurement);

    // Display the measurement using a larger font.
    M5.Display.setTextSize(2);

    if (M5.Display.textWidth(displayedValue.c_str()) >
        M5.Display.width() - 8)
    {
        M5.Display.setTextSize(1);
    }

    M5.Display.setCursor(4, 44);
    M5.Display.println(displayedValue);

    M5.Display.setTextSize(1);
    M5.Display.setCursor(4, M5.Display.height() - 10);
    M5.Display.println("Shake for next message");
}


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
        restoreSubscriptions();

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


// Shake detection and speaker notification settings.
static constexpr unsigned long IMU_INTERVAL_MS = 40;
static constexpr unsigned long SHAKE_COOLDOWN_MS = 800;
static constexpr float SHAKE_THRESHOLD_G = 0.65f;
static constexpr float SHAKE_REARM_G = 0.20f;
static constexpr float BEEP_FREQUENCY_HZ = 1800.0f;
static constexpr unsigned long BEEP_DURATION_MS = 100;
static constexpr unsigned long BEEP_DRAIN_MS = 60;
static constexpr uint8_t SPEAKER_VOLUME = 80;

// Enable in config.h only if a compatible external SPK HAT is attached.
#ifndef MQTT_USE_SPEAKER_HAT
#define MQTT_USE_SPEAKER_HAT 0
#endif

static bool imuHasSample = false;
static bool beepPending = false;
static bool speakerActive = false;
static bool resumeMic = false;
static bool speakerWarned = false;
static unsigned long beepStarted = 0;
static bool recordingRequested = false;

// FUNCTION      : startSpeaker
// DESCRIPTION   : Starts the speaker without interrupting a recording.
// RETURNS       : bool - True if speaker initialization succeeded.
bool startSpeaker()
{
    if (micPending || speakerActive)
    {
        return false;
    }

    if (!M5.Speaker.isEnabled())
    {
        if (!speakerWarned)
        {
            Serial.println("Speaker unavailable: check model or SPK HAT.");
            speakerWarned = true;
        }
        return false;
    }

    resumeMic = micOK;
    if (resumeMic)
    {
        M5.Mic.end();
        micOK = false;
    }

    if (!M5.Speaker.begin())
    {
        Serial.println("Speaker initialization failed");
        if (resumeMic)
        {
            micOK = M5.Mic.begin();
        }
        resumeMic = false;
        return false;
    }

    M5.Speaker.setVolume(SPEAKER_VOLUME);
    speakerActive = true;
    return true;
}


// FUNCTION      : finishSpeaker
// DESCRIPTION   : Stops the speaker and restores microphone access.
// RETURNS       : void
void finishSpeaker()
{
    M5.Speaker.end();
    speakerActive = false;

    if (resumeMic)
    {
        micOK = M5.Mic.begin();
        if (!micOK)
        {
            Serial.println("Microphone restart failed");
        }
    }

    resumeMic = false;
}


// FUNCTION      : serviceSpeaker
// DESCRIPTION   : Plays a short notification without blocking the loop.
//                 Waits for the current recording to finish first.
// RETURNS       : void
void serviceSpeaker()
{
    if (speakerActive)
    {
        if (M5.Speaker.isPlaying() ||
            millis() - beepStarted < BEEP_DURATION_MS + BEEP_DRAIN_MS)
        {
            return;
        }

        finishSpeaker();
    }

    if (!beepPending || micPending)
    {
        return;
    }

    beepPending = false;
    if (startSpeaker())
    {
        if (M5.Speaker.tone(BEEP_FREQUENCY_HZ, BEEP_DURATION_MS))
        {
            beepStarted = millis();
            Serial.println("Shake: notification beep queued");
        }
        else
        {
            Serial.println("Shake: beep failed");
            finishSpeaker();
        }
    }
}


// FUNCTION      : pollShake
// DESCRIPTION   : Uses acceleration magnitude to detect a shake.
//                 A cooldown and rearm threshold prevent repeated beeps.
// PARAMETERS    : unsigned long now - Current uptime in milliseconds.
// RETURNS       : void
void pollShake(unsigned long now)
{
    static unsigned long lastPoll = 0;
    static unsigned long lastShake = 0;
    static bool armed = true;

    if (now - lastPoll < IMU_INTERVAL_MS)
    {
        return;
    }

    lastPoll = now;

    if (!M5.Imu.update())
    {
        return;
    }

    imuHasSample = true;
    auto imu = M5.Imu.getImuData();

    float magnitude = sqrtf(
        imu.accel.x * imu.accel.x +
        imu.accel.y * imu.accel.y +
        imu.accel.z * imu.accel.z
    );

    float disturbance = fabsf(magnitude - 1.0f);

    if (disturbance < SHAKE_REARM_G)
    {
        armed = true;
    }

    if (armed && disturbance > SHAKE_THRESHOLD_G &&
        (lastShake == 0 || now - lastShake >= SHAKE_COOLDOWN_MS))
    {
        armed = false;
        lastShake = now;

        displayLocked = false;
        displayedTopic = "";
        displayedValue = "";
        displayDirty = true;
        beepPending = true;

        Serial.println("Shake: display unlocked for next incoming message");
    }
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
    bool haveImu = imuHasSample;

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

    if (MQTT_USE_SPEAKER_HAT)
    {
        cfg.external_speaker.hat_spk = true;
    }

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
    mqtt.setCallback(onMqttMessage);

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
        // Count the same click that triggers audio recording.
        ++buttonACount;
        Serial.printf("Button A count: %lu\n", buttonACount);
        recordingRequested = true;
    }

    if (recordingRequested && !speakerActive && !micPending)
    {
        recordingRequested = false;

        if (!micOK)
        {
            Serial.println("Audio: microphone unavailable");
        }
        else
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
        if (sendingData)
        {
            if (publishAudioMetadata(sizeof(micSamples)))
            {
                Serial.println("Audio metadata published");
            }
            else
            {
                Serial.println("Audio metadata failed");
            }
        }
        else
        {
            Serial.println("Audio metadata skipped (sending OFF)");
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

        static uint32_t recordingId = 0;
        recordingId++;
        String audioTopic = baseTopic + "mic/bytes";
        unsigned int sentChunks = 0;
        for (size_t i = 0; i < totalChunks; i++)
        {
            size_t startByte = i * AUDIO_CHUNK_BYTES;
            size_t chunkBytes = totalBytes - startByte;

            if (chunkBytes > AUDIO_CHUNK_BYTES)
            {
                chunkBytes = AUDIO_CHUNK_BYTES;
            }
            uint8_t packet[8 + AUDIO_CHUNK_BYTES] = {0};

            for (int b = 0; b < 4; b++)
            {
                packet[b] = (recordingId >> (8 * b)) & 0xFF;
            }
            packet[4] = i & 0xFF;
            packet[5] = (i >> 8) & 0xFF;
            packet[6] = totalChunks & 0xFF;
            packet[7] = (totalChunks >> 8) & 0xFF;

            memcpy(
                packet + 8,
                reinterpret_cast<const uint8_t*>(micSamples) + startByte,
                chunkBytes
            );

            unsigned int packetSize = 8 + chunkBytes;
            if (!sendingData || !mqtt.connected())
            {
                Serial.println("Audio: sending is OFF or MQTT disconnected");
                break;
            }
            bool published = mqtt.publish(
                audioTopic.c_str(),
                packet,
                packetSize,
                false
            );
            if (!published)
            {
                Serial.printf("Audio: chunk %u failed\n", (unsigned)i);
                break;
            }
            sentChunks++;

            Serial.printf(
                "Audio: sent chunk %u/%u (%u bytes)\n",
                (unsigned)(i + 1),
                (unsigned)totalChunks,
                packetSize
            );

            mqtt.loop();
        }
        Serial.printf(
            "Audio: published %u/%u chunks\n",
            sentChunks,
            (unsigned)totalChunks
        );        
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

    // Detect shakes independently of sensor transmission.
    pollShake(now);
    serviceSpeaker();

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

        if (sendingData)
        {
            publishReadings();
        }
    }

    // Continue servicing the speaker and update the GUI.
    serviceSpeaker();
    renderDisplay();
}
