# Plug2View and Home Assistant

Keep the existing Google Home link, phone notification and display routines.
The camera can report motion to Home Assistant independently. Choose **one**
motion source below to avoid duplicate entities and automations. Neither
route requires camera credentials in Google Home scripts.

## Start with no broker

Use the [RESTful binary sensor](https://www.home-assistant.io/integrations/binary_sensor.rest/)
in [plug2view.yaml](plug2view.yaml). No camera installation or firmware restart
is required. In Home Assistant's configuration directory, copy the file to
`packages/plug2view.yaml`. If packages are not already enabled, add the following
under the existing `homeassistant` section of `configuration.yaml`, creating
the section only if missing.

```yaml
homeassistant:
  packages: !include_dir_named packages
```

Add these values to Home Assistant's private `secrets.yaml` (next to
`configuration.yaml`). Replace all placeholders with the camera's actual
HTTPS name, port and existing viewer login, not your Google account.

```yaml
plug2view_motion_url: "https://camera.example.com:8443/api/motion"
plug2view_username: "YOUR_CAMERA_USERNAME"
plug2view_password: "YOUR_CAMERA_PASSWORD"
```

On the home network, resolve the name on the camera's certificate to its
LAN address using local DNS or a host override. The router may not support
loopback through its public address. Keep TLS verification enabled. The
viewer login also controls the camera, so protect the HA host and backups.

Check the HA configuration, restart HA and find **Plug2View Motion** in
Developer Tools → States. Walk past the camera with detection armed and
verify that motion clears after the detector's post-roll. The package reads
`/api/motion` every two seconds and filters disabled or suppressed samples.
Very short events and outages can be missed. A stalled detector can leave a
cached snapshot until the camera watchdog recovers it. The optional MQTT path
checks sample freshness directly.

For video, try the [Generic Camera integration](https://www.home-assistant.io/integrations/generic/).
Use the same HTTPS origin with `/hls/live.m3u8` as Stream Source and enter the
Basic credentials in the separate login fields. HLS needs a mounted FAT32 SD
card with 32 MB free and can take several seconds to start. Keep stream preload
off to avoid continuous SD writes. Snapshot capture at `/?action=snapshot` is
best effort. HA playback and casting require separate testing.

## Optional MQTT discovery

Use this path for push updates. The broker can run on the same machine as HA.
Set up HA's [MQTT integration](https://www.home-assistant.io/integrations/mqtt/)
with discovery enabled and the default `homeassistant` prefix. The broker and
HA must remain reachable. A phone hosting either service needs reliable
background execution. Standard Android is not an official HA server target.

The standalone MIPS publisher reads the same local motion snapshot as Google
twice per second. It does not open a camera stream, listen on a port, accept
commands, or publish any video or credentials to topics. Discovery covers
the motion binary sensor only. A broker outage does not stop camera recording
or Google Home. On reconnection it sends current state, without replaying
missed events.

This small client uses **unencrypted MQTT 3.1.1 over TCP** to an RFC 1918 IPv4
address only. Use it only on an isolated trusted LAN. Never forward the broker
port to the internet. Use a dedicated publish-only broker account with its own
password. The login is stored in a private camera file and travels in cleartext
on the LAN, including during provisioning. Prefer HTTPS REST if the network
is untrusted. The two credentials may both be empty for an isolated test broker.

Merge this section into the ignored `config.local.json`. Use the broker's
reserved LAN address and a stable, unique device ID of up to 23 lowercase
letters, digits and underscores, starting with a letter.

```json
{
  "mqtt": {
    "enabled": true,
    "host": "192.168.1.20",
    "port": 1883,
    "deviceId": "plug2view",
    "username": "camera_publisher",
    "password": "REPLACE_WITH_DEDICATED_PASSWORD"
  }
}
```

From the repository root, with Zig on PATH or `--zig <path-to-zig>`:

```sh
node tools/build.js mqtt
node tools/configure.js --check
node tools/configure.js --apply
```

**Apply replaces the full camera configuration and restarts camera services.**
Check the other local settings first, especially `motion.MOTION`, Google,
Wi-Fi and certificates. Use a quiet period with no important recording in
progress. A normal fresh install requires the configuration step above to
add MQTT. To disable, set `mqtt.enabled` to false and apply again. This stops the
publisher and empties its active configuration. Remove the retained discovery
record by publishing a zero-length retained message to its config topic with
a broker admin tool if retiring the device or changing its ID.

For the example ID, grant publish access only to these topics.

| Topic | Behavior |
| --- | --- |
| `homeassistant/binary_sensor/plug2view/motion/config` | Retained HA discovery |
| `plug2view/plug2view/availability` | Retained online or offline, with offline last will |
| `plug2view/plug2view/motion` | ON or OFF, non-retained to prevent stale motion on restart |

The publisher uses QoS 1. It repeats current state every 15 seconds, marks
samples older than five seconds offline, and backs off reconnects to one
minute. HA expires the sensor after 45 seconds without a fresh state.
Broker permissions must allow retained messages and the offline will.

## Verification

```sh
npm install --prefix .build/mqtt-tools --ignore-scripts aedes@0.51.3 yaml@2
node tools/test-configuration.js
node tools/test-ha-rest.js
node tools/build.js mqtt
node tools/test-mqtt.js
```

The REST check uses the configured camera's LAN address with the certificate
name from `google.PUBLIC_ORIGIN`. It verifies YAML and three fresh HTTPS samples.
The MQTT test uses a disposable broker on the PC and a temporary publisher
on the camera. It exercises discovery, broker disconnect, detector transitions,
suppression, stale data, recovery and last will using only synthetic input.
The test broker accepts connections only from the configured camera.
Neither test runs Home Assistant or modifies Google Home.
