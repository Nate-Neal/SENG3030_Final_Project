import ssl
import uuid
import paho.mqtt.client as mqtt


class MQTTClient:

    def __init__(self, config, on_topic, on_status):
        self.config = config
        self.on_topic = on_topic
        self.on_status = on_status
        self.connected = False

        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2,
            client_id=f"control-panel-{uuid.uuid4().hex[:8]}"
        )

        self.client.on_connect = self.on_connect
        self.client.on_disconnect = self.on_disconnect
        self.client.on_message = self.on_message

    def connect(self):
        settings = self.config["mqtt"]

        self.client.username_pw_set(
            settings["username"],
            settings["password"]
        )

        if settings["use_tls"]:
            self.client.tls_set(
                ca_certs=settings["ca_cert"] or None,
                cert_reqs=ssl.CERT_REQUIRED
            )

        self.client.connect_async(
            settings["broker"],
            settings["port"],
            keepalive=60
        )

        self.client.loop_start()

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

    def on_disconnect(self, client, userdata,
                      flags, reason_code, properties):

        self.connected = False
        self.on_status("Disconnected")

    def on_message(self, client, userdata, message):
        self.on_topic(message.topic)

    def subscribe_device(self, device, topic):
        return self.send_command(device, topic, "subscribe")

    def unsubscribe_device(self, device, topic):
        return self.send_command(device, topic, "unsubscribe")

    def send_command(self, device, topic, action):

        if not self.connected:
            raise ConnectionError("MQTT is not connected.")

        controller = self.config["controller"]["username"]

        command_topic = f"{controller}/{device}/{action}"

        result = self.client.publish(
            command_topic,
            topic,
            qos=1,
            retain=False
        )

        return result

    def disconnect(self):
        self.client.disconnect()
        self.client.loop_stop()