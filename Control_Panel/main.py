# File: main.py
# Project: SENG3030 Final Project - IoT Prototype
# Programmer: Toro-Abasi Udo, Nathanael A. Tsyaem
# First Version: November 6, 2026
# Description: This file creates the Control Panel interface.
#              It connects to MQTT, displays discovered topics,
#              lets users select devices and request subscriptions,
#              and displays connection messages.
import json
import queue
import tkinter as tk
from tkinter import ttk, messagebox
from pathlib import Path

from mqtt_client import MQTTClient


class ControlPanel:

    # FUNCTION      : __init__
    # DESCRIPTION   : Initializes the Control Panel, loads settings,
    #                 creates the interface, and prepares MQTT communication.
    # PARAMETERS    : root - Main Tkinter window.
    # RETURNS       : None
    def __init__(self, root):
        self.root = root
        self.root.title("SENG3030 - IoT Control Panel")
        self.root.geometry("900x600")
        self.root.minsize(800, 650)
        self.config = self.load_config()
        self.topics = set()
        self.events = queue.Queue()

        self.device_var = tk.StringVar()
        self.topic_var = tk.StringVar()
        self.status_var = tk.StringVar(value="Disconnected")

        self.mqtt = MQTTClient(
            self.config,
            self.receive_topic,
            self.update_status
        )

        self.create_widgets()

        self.root.protocol("WM_DELETE_WINDOW", self.close)
        self.root.after(100, self.process_events)

    # FUNCTION      : load_config
    # DESCRIPTION   : Reads the Control Panel settings from config.json.
    # PARAMETERS    : None
    # RETURNS       : dict - Configuration settings.
    def load_config(self):
        config_path = Path(__file__).parent / "config.json"

        with open(config_path, "r", encoding="utf-8") as file:
            return json.load(file)

    # FUNCTION      : create_widgets
    # DESCRIPTION   : Creates the interface elements for the Control Panel.
    # PARAMETERS    : None
    # RETURNS       : None
    def create_widgets(self):

        container = ttk.Frame(self.root, padding=20)
        container.pack(fill="both", expand=True)

        ttk.Label(
            container,
            text="IoT Control Panel",
            font=("Segoe UI", 24, "bold")
        ).pack(anchor="w")

        ttk.Label(
            container,
            text="SENG3030 Final Project"
        ).pack(anchor="w", pady=(0, 15))

        # MQTT connection section
        connection_frame = ttk.LabelFrame(
            container,
            text="MQTT Connection",
            padding=10
        )
        connection_frame.pack(fill="x", pady=5)

        ttk.Label(
            connection_frame,
            textvariable=self.status_var
        ).pack(side="left")

        ttk.Button(
            connection_frame,
            text="Connect",
            command=self.connect
        ).pack(side="right", padx=5)

        ttk.Button(
            connection_frame,
            text="Disconnect",
            command=self.disconnect
        ).pack(side="right", padx=5)

        # Target device section
        device_frame = ttk.LabelFrame(
            container,
            text="Target Device",
            padding=10
        )
        device_frame.pack(fill="x", pady=5)

        ttk.Label(
            device_frame,
            text="Select device:"
        ).pack(side="left", padx=5)

        devices = self.config["devices"]

        self.device_dropdown = ttk.Combobox(
            device_frame,
            textvariable=self.device_var,
            values=devices,
            state="readonly",
            width=40
        )
        self.device_dropdown.pack(side="left", padx=5)

        if devices:
            self.device_dropdown.current(0)

        # Discovered MQTT topics section
        topics_frame = ttk.LabelFrame(
            container,
            text="Discovered MQTT Topics",
            padding=10
        )
        topics_frame.pack(fill="both", expand=True, pady=5)

        self.topic_list = tk.Listbox(
            topics_frame,
            font=("Consolas", 11),
            height=6,
            exportselection=False
        )

        self.topic_list.pack(
            side="left",
            fill="both",
            expand=True
        )

        scrollbar = ttk.Scrollbar(
            topics_frame,
            orient="vertical",
            command=self.topic_list.yview
        )
        scrollbar.pack(side="right", fill="y")

        self.topic_list.configure(
            yscrollcommand=scrollbar.set
        )

        self.topic_list.bind(
            "<<ListboxSelect>>",
            self.select_topic
        )

        # Subscription controls
        subscription_frame = ttk.LabelFrame(
            container,
            text="Subscription Controls",
            padding=10
        )
        subscription_frame.pack(fill="x", pady=5)

        ttk.Entry(
            subscription_frame,
            textvariable=self.topic_var
        ).pack(fill="x", pady=5)

        button_frame = ttk.Frame(subscription_frame)
        button_frame.pack(fill="x")

        ttk.Button(
            button_frame,
            text="Subscribe",
            command=self.subscribe
        ).pack(side="left", padx=5)

        ttk.Button(
            button_frame,
            text="Unsubscribe",
            command=self.unsubscribe
        ).pack(side="left", padx=5)

        # Activity log
        log_frame = ttk.LabelFrame(
            container,
            text="Activity Log",
            padding=10
        )
        log_frame.pack(fill="x", pady=5)

        self.log = tk.Text(
            log_frame,
            height=5,
            state="disabled",
            font=("Consolas", 10)
        )
        self.log.pack(fill="x")

    # FUNCTION      : connect
    # DESCRIPTION   : Attempts to connect to the MQTT broker
    #                 and displays an error if connection fails.
    # PARAMETERS    : None
    # RETURNS       : None
    def connect(self):
        try:
            self.status_var.set("Connecting...")
            self.mqtt.connect()
        except Exception as error:
            self.status_var.set("Connection failed")
            messagebox.showerror("Connection Error", str(error))

    # FUNCTION      : disconnect
    # DESCRIPTION   : Disconnects from MQTT and updates the connection status.
    # PARAMETERS    : None
    # RETURNS       : None
    def disconnect(self):
        self.mqtt.disconnect()
        self.status_var.set("Disconnected")

    # FUNCTION      : receive_topic
    # DESCRIPTION   : Adds a received MQTT topic to the event queue.
    # PARAMETERS    : topic - MQTT topic received.
    # RETURNS       : None
    def receive_topic(self, topic):
        self.events.put(("topic", topic))

    # FUNCTION      : update_status
    # DESCRIPTION   : Adds a connection status message to the event queue.
    # PARAMETERS    : status - Current connection status.
    # RETURNS       : None
    def update_status(self, status):
        self.events.put(("status", status))

    # FUNCTION      : process_events
    # DESCRIPTION   : Processes queued MQTT events and updates the interface.
    #                 It checks for new events every 100 milliseconds.
    # PARAMETERS    : None
    # RETURNS       : None
    def process_events(self):
        while True:
            try:
                event_type, value = self.events.get_nowait()
            except queue.Empty:
                break

            if event_type == "topic":
                self.add_topic(value)

            elif event_type == "status":
                self.status_var.set(value)
                self.write_log(value)

        self.root.after(100, self.process_events)

    # FUNCTION      : add_topic
    # DESCRIPTION   : Adds a newly discovered MQTT topic to the topic list.
    #                 Duplicate topics are ignored.
    # PARAMETERS    : topic - MQTT topic to add.
    # RETURNS       : None
    def add_topic(self, topic):
        if topic not in self.topics:
            self.topics.add(topic)
            self.topic_list.insert(tk.END, topic)

    # FUNCTION      : select_topic
    # DESCRIPTION   : Handles the selection of an MQTT topic from the list.
    # PARAMETERS    : event - Tkinter event object.
    # RETURNS       : None
    def select_topic(self, event):
        selection = self.topic_list.curselection()

        if selection:
            topic = self.topic_list.get(selection[0])
            self.topic_var.set(topic)

    # FUNCTION      : subscribe
    # DESCRIPTION   : Requests a subscription for the selected device and topic.
    # PARAMETERS    : None
    # RETURNS       : None
    def subscribe(self):
        self.send_subscription_command("subscribe")

    # FUNCTION      : unsubscribe
    # DESCRIPTION   : Requests removal of a subscription from the selected device.
    # PARAMETERS    : None
    # RETURNS       : None
    def unsubscribe(self):
        self.send_subscription_command("unsubscribe")

    # FUNCTION      : send_subscription_command
    # DESCRIPTION   : Sends a subscription or unsubscription command to the MQTT broker.
    # PARAMETERS    : action - Either "subscribe" or "unsubscribe".
    # RETURNS       : None
    def send_subscription_command(self, action):
        device = self.device_var.get()
        topic = self.topic_var.get().strip()

        if not device or not topic:
            messagebox.showwarning(
                "Missing Information",
                "Select a device and an MQTT topic."
            )
            return

        try:
            if action == "subscribe":
                result = self.mqtt.subscribe_device(device, topic)
            else:
                result = self.mqtt.unsubscribe_device(device, topic)

            if result.rc != 0:
                raise RuntimeError(
                    f"MQTT publish failed: {result.rc}"
                )

            self.write_log(
                f"{action.upper()} requested: {device} -> {topic}"
            )

        except Exception as error:
            messagebox.showerror("MQTT Error", str(error))
    # FUNCTION      : write_log
    # DESCRIPTION   : Adds a message to the activity log
    #                 and scrolls to the latest entry.
    # PARAMETERS    : message - Text to display in the log.
    # RETURNS       : None
    def write_log(self, message):
        self.log.configure(state="normal")
        self.log.insert(tk.END, message + "\n")
        self.log.see(tk.END)
        self.log.configure(state="disabled")

    # FUNCTION      : close
    # DESCRIPTION   : Disconnects from MQTT and closes the Control Panel.
    # PARAMETERS    : None
    # RETURNS       : None
    def close(self):
        self.mqtt.disconnect()
        self.root.destroy()


if __name__ == "__main__":
    root = tk.Tk()
    app = ControlPanel(root)
    root.mainloop()