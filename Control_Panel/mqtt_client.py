# File: mqtt_client.py
# Project: SENG3030 Final Project - IoT Prototype
# Programmer: Toro-Abasi Udo, Nathanael A. Tsyaem
# First Version: November 6, 2026
# Description: This file manages MQTT communication for the Control Panel.
#              It connects to the broker, discovers MQTT topics, sends
#              subscription commands, and reports connection status.
#
# Reference: Eclipse Paho MQTT Python documentation
# https://eclipse.dev/paho/clients/python/docs/
# Adaptation: MQTT communication for our IoT Control Panel.

import ssl
import uuid
import paho.mqtt.client as mqtt


class MQTTClient:

    # FUNCTION      : __init__
    # DESCRIPTION   : Initializes the MQTT client, loads connection settings,
    #                 registers callbacks, and configures secure communication.
    # PARAMETERS    : config - MQTT and Control Panel settings.
    #                 on_topic - Function called when a topic is received.
    #                 on_status - Function called when connection status changes.
    # RETURNS       : None
    def __init__(self, config, on_topic, on_status):
        self.config = config
        self.on_topic = on_topic
        self.on_status = on_status
        self.connected = False
        self.started = False

        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"control-panel-{uuid.uuid4().hex[:8]}"
        )

        self.client.on_connect = self.on_connect
        self.client.on_disconnect = self.on_disconnect
        self.client.on_message = self.on_message
        self.client.on_connect_fail = self.on_connect_fail

        settings = self.config["mqtt"]

        self.client.username_pw_set(
            settings["username"],
            settings["password"]
        )

        # Configure TLS only once.
        if settings["use_tls"]:
            self.client.tls_set(
                ca_certs=settings["ca_cert"] or None,
                cert_reqs=ssl.CERT_REQUIRED
            )

        self.client.enable_logger()

    # FUNCTION      : connect
    # DESCRIPTION   : Starts an asynchronous connection to the MQTT broker.
    #                 Prevents starting the connection loop more than once.
    # PARAMETERS    : None
    # RETURNS       : None
    def connect(self):

        if self.started:
            return

        settings = self.config["mqtt"]

        self.client.connect_async(
            settings["broker"],
            settings["port"],
            keepalive=60
        )

        self.client.loop_start()
        self.started = True

    # FUNCTION      : on_connect
    # DESCRIPTION   : Handles the result of an MQTT connection attempt.
    #                 Subscribes to the discovery topic when connected.
    # PARAMETERS    : client - MQTT client.
    #                 userdata - Optional user data.
    #                 flags - Connection information.
    #                 reason_code - Connection result.
    #                 properties - MQTT properties.
    # RETURNS       : None
    def on_connect(self, client, userdata, flags,
                   reason_code, properties):

        if reason_code == 0:
            self.connected = True

            client.subscribe(
                self.config["discovery"]["topic"]
            )

            self.on_status("Connected")
        else:
            self.connected = False
            self.on_status(f"Connection failed: {reason_code}")

    # FUNCTION      : on_connect_fail
    # DESCRIPTION   : Handles the failure of an MQTT connection attempt.
    # PARAMETERS    : client - MQTT client.
    #                 userdata - Optional user data.
    # RETURNS       : None
    def on_connect_fail(self, client, userdata):
        self.connected = False
        self.on_status("Connection attempt failed. Retrying...")

    # FUNCTION      : on_disconnect
    # DESCRIPTION   : Updates the connection status when MQTT disconnects.
    # PARAMETERS    : client - MQTT client.
    #                 userdata - Optional user data.
    #                 flags - Disconnection information.
    #                 reason_code - Disconnection reason.
    #                 properties - MQTT properties.
    # RETURNS       : None
    def on_disconnect(self, client, userdata,
                      flags, reason_code, properties):

        self.connected = False
        self.on_status("Disconnected")

    # FUNCTION      : on_message
    # DESCRIPTION   : Passes received MQTT topic names to the Control Panel.
    # PARAMETERS    : client - MQTT client.
    #                 userdata - Optional user data.
    #                 message - Received MQTT message.
    # RETURNS       : None
    def on_message(self, client, userdata, message):
        self.on_topic(message.topic)

    # FUNCTION      : subscribe_device
    # DESCRIPTION   : Requests that a device subscribe to an MQTT topic.
    # PARAMETERS    : device - Target device.
    #                 topic - MQTT topic to subscribe to.
    # RETURNS       : MQTT publish result.
    def subscribe_device(self, device, topic):
        return self.send_command(device, topic, "subscribe")

    # FUNCTION      : unsubscribe_device
    # DESCRIPTION   : Requests that a device unsubscribe from an MQTT topic.
    # PARAMETERS    : device - Target device.
    #                 topic - MQTT topic to unsubscribe from.
    # RETURNS       : MQTT publish result.
    def unsubscribe_device(self, device, topic):
        return self.send_command(device, topic, "unsubscribe")

    # FUNCTION      : send_command
    # DESCRIPTION   : Builds and publishes a subscription command
    #                 for the selected device using MQTT.
    # PARAMETERS    : device - Target device.
    #                 topic - MQTT topic requested.
    #                 action - Subscribe or unsubscribe.
    # RETURNS       : MQTT publish result.
    def send_command(self, device, topic, action):

        if not self.connected:
            raise ConnectionError("MQTT is not connected.")

        controller = self.config["controller"]["username"]
        prefix = self.config["controller"]["command_prefix"].strip("/")

        command_topic = f"{controller}/{device}/{action}"

        if prefix:
            command_topic = f"{prefix}/{command_topic}"

        result = self.client.publish(
            command_topic,
            topic,
            qos=1,
            retain=False
        )

        return result

    # FUNCTION      : disconnect
    # DESCRIPTION   : Disconnects from MQTT and stops the network loop.
    # PARAMETERS    : None
    # RETURNS       : None
    def disconnect(self):
        if self.started:
            self.client.disconnect()
            self.client.loop_stop()
            self.started = False

        self.connected = False