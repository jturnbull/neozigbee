# Connecting Zigbee2MQTT to neoApp

I tested a Sonoff coordinator with Zigbee2MQTT. If you’re setting up a new network, follow the [Zigbee2MQTT getting started guide](https://www.zigbee2mqtt.io/guide/getting-started/) to connect the coordinator and MQTT broker and open the web interface. If you already have a network, use its existing coordinator and settings.

The neoStat scans channels 11 to 26 and uses standard Zigbee joining. A network that requires a unique installation code won’t accept it. The thermostat can join any compatible network accepting devices during its two-minute search.

## Install the converter

The [site command](../README.md#back-up-and-install-the-hub-software) generates the converter from the addresses in your hub’s room list. The file in the source tree is a template.

1. Find the Zigbee2MQTT data directory containing its `configuration.yaml`. Create `external_converters` there and copy `$P/site/neostat.mjs` from the VM into it.
2. Copy `ca.crt`, `converter.crt`, `converter.key` and `direct.json` from `$P/site/tls/converter/` into `/config/neostat/` on the Zigbee2MQTT machine. These paths must be readable by the Zigbee2MQTT process. In Docker, mount that directory at `/config/neostat/` inside the container.
3. In Zigbee2MQTT 2.11.0 and later, [enable external JavaScript](https://www.zigbee2mqtt.io/advanced/more/external_converters.html) in `configuration.yaml`. Add the setting to the existing `advanced` section if there is one.

```yaml
advanced:
  enable_external_js: true
```

Restart Zigbee2MQTT and check the startup log for `neostat.mjs` and any loading errors. The converter opens a TLS connection to the neoHub on TCP port 8443 for each paired thermostat. The source IP seen by the hub must match `ZIGBEE_IP`, even if Zigbee2MQTT runs inside a container. The MQTT broker may be on another machine.

[Move the first room](../README.md#move-a-room) once the converter is loaded.

## Check a room

Match the device’s IEEE address to the address printed by `migrate`. Once the interview completes, the model should be `neoStat-V2-standalone`. Refresh the local temperature in the device’s **Exposes** tab. For an [MQTT read](https://www.zigbee2mqtt.io/guide/usage/mqtt_topics_and_messages.html), the equivalent payload is `{"local_temperature":""}` on `zigbee2mqtt/FRIENDLY_NAME/get`, using the configured base topic and Zigbee2MQTT name. That name can differ from the room name in neoApp.

For a heating zone, the reply includes `local_temperature`, `occupied_heating_setpoint` and `firmware_version`. A timeclock reports `timeclock: true`, `timer_mode` and `timer_output`. The read starts the bridge connection. Use the original neoApp room name for [the connect command](../README.md#move-a-room).

The bridge checks all ten data blocks before switching the room. To change the target from neoApp, the thermostat must have a valid temperature reading and be in normal heating mode with no active hold or holiday. I tested heating and timeclock schedule edits in simulation. The [MQTT commands](#mqtt-commands-with-readback) are tested against a simulated thermostat. The converter’s explicit `sync_clock` command uses Europe/London time.

## MQTT commands with readback

Any MQTT client can use the generated converter. A fresh status includes the device address in `neo_ieee` and a Unix timestamp in milliseconds in `neo_status_time`.

To read a programme, publish a non-retained message to `zigbee2mqtt/FRIENDLY_NAME/set`. This JavaScript example builds the payload from a fresh status using Node.js.

```js
import { randomUUID } from "node:crypto";

const request_id = randomUUID().replaceAll("-", "");
const payload = JSON.stringify({
  neozigbee_command: {
    ieee: status.neo_ieee,
    key: "read_programme",
    value: null,
    request_id,
    expires: Date.now() + 15000,
  },
});
```

Subscribe to the room’s state topic before sending. Match `neo_receipt` to the request ID before using the reply. The converter checks the address and requires a future deadline within 30 seconds when the command starts. Keep the client and Zigbee2MQTT clocks synchronised.

Set `key` and `value` to one of these. Send numbers as JSON numbers. `switching_differential` takes a string.

| Key | Zone | Value |
| --- | --- | --- |
| `read_programme` | Both | `null` |
| `timer_mode` | Timer | `auto`, `standby`, `away`, `override_on` or `override_off` |
| `occupied_heating_setpoint` | Heating | 5 to 30 °C in steps of 0.5 |
| `hold_temperature` | Heating | 5 to 30 °C in steps of 0.5 |
| `hold_minutes` | Heating | 0 to 5,999. Use 0 to cancel. |
| `holiday_minutes` | Heating | 0 to 143,999. Use 0 to cancel. |
| `setback_mode` | Heating | `normal`, `frost` or `away` |
| `frost_temperature` | Heating | 7 to 17 °C in whole degrees |
| `adjustment_limit` | Heating | 0 to 10 °C in whole degrees. 0 removes the limit. |
| `output_delay` | Heating | 0 to 15 minutes |
| `switching_differential` | Heating | `"0.5"`, `"1"`, `"2"` or `"3"` °C |
| `preheat_hours` | Heating | 0 to 5 hours |

Set `hold_temperature` before starting a hold with `hold_minutes`. Cancel any hold or holiday before changing `setback_mode`. The target can’t be changed during a holiday or while a setback is active, and has to stay within the adjustment limit.

Both timer overrides last 30 minutes. A receipt confirms the device setting. Check `timer_output` separately for the reported output. If a receipt is missing, read the device state before retrying.

Keep the broker private and restrict write access. The address check protects against a reassigned friendly name and provides no authentication.

## If the room stays offline

* **Unrecognised device.** Compare the IEEE address with the one printed by `site`. Check the generated converter is loaded and the interview has completed.
* **Readings in Zigbee2MQTT but no direct link.** Check the four files inside the running service, the IP addresses, both clocks and TCP port 8443. Restart Zigbee2MQTT after replacing the files, then request a fresh reading.
* **Direct link available but the route check fails.** Compare the panel target and output with the values at handover. A scheduled change during the transfer can prevent the route being saved. See [recovery](recovery.md#if-a-transfer-stops).
