# Recovery and manual pairing

## After a power cut

If the thermostat loses its time, it can start from the firmware build date. The programme can then run at the wrong time. When the thermostat rejoins, the bridge sends a fresh clock reading to the neoHub on the next successful status poll. The hub decides whether to correct it.

Check the panel time and the current target against the programme. In Zigbee2MQTT, refresh `device_clock` in **Exposes**. If the time is still wrong and the thermostat uses UK local time, set `sync_clock` to `sync`. This uses the Zigbee2MQTT host’s clock in Europe/London time. Refresh `device_clock` again and check the active programme and any overrides.

## If the hub doesn’t appear

The card and the installed system use different Ethernet addresses. The card requests a DHCP lease as `neo-sd` with MAC address `02:4e:45:4f:22:18`. On internal storage the hub uses its original MAC and needs the address supplied as `--bind`. Both use the same SSH key and port 2222.

From the VM, [restore the shell variables](hub.md#set-up-the-build-machine) if necessary. To see which address the SSH alias is using, run

```sh
ssh -F "$P/ssh" -G neo-sd | grep '^hostname '
```

If the card is running, use its current lease in [the SSH configuration](hub.md#connect-to-the-hub). If the installed system is running, use [the hub’s reserved IP](hub.md#switch-back-to-internal-storage). SSH can come up before the hub application. If `status` still fails after startup, these logs show the DHCP lease and application startup.

```sh
ssh -F "$P/ssh" neo-sd 'cat /run/leased; tail -n 30 /run/link/boot.log /run/link/app.log'
```

Before installation, removing the card and returning both switches to internal boot restores normal operation. After installation the internal boot partition has changed.

## If a transfer stops

The migration tool writes `$P/site/pending.json` before starting the transfer. A confirmed handover renames it to the thermostat’s IEEE address with a `.json` suffix. Neither file establishes that the new coordinator accepted the device.

| Last result | What to check |
| --- | --- |
| Preflight only | No firmware was sent. Check the named room, cloud connection and original radio status before [moving the room](../README.md#move-a-room). |
| Transfer stopped before `Open pairing` | The firmware and network state may be uncertain. If the thermostat still reports stock v35 or you can’t confirm the revision, the tool has no automatic recovery path. Keep `pending.json` and the matching build. A completed byte count alone doesn’t confirm installation. The tool blocks further transfers while the record is pending. |
| `Open pairing` appeared but the search timed out | The thermostat acknowledged the handover. If it’s unpaired, use [panel pairing](#pair-from-the-panel). |
| Zigbee2MQTT shows the expected IEEE address and v40 | [Check the converter and bridge](zigbee2mqtt.md#check-a-room), then run `connect` for the original room. It accepts a matching pending record or receipt and doesn’t resend the firmware. |
| `Route saved` followed by a timeout | The saved route may already be active. Check `status` once the app restarts. A room shown as `direct online` already uses the bridge. |

If `connect` reports a changed target or output, compare the panel with the values at handover. The command requires them to match. A scheduled change during migration can trigger this check. There’s no automatic retry for an unconfirmed update or command to force a conflicting route.

## Pair from the panel

On an unpaired neoStat running v40, open joining on the intended coordinator. Briefly tap **✓** on **SETUP**, then tap **✓** once at **01**. When the mesh icon appears, match the IEEE address in Zigbee2MQTT to the one printed by `site` and close joining. Return to [the room checks](zigbee2mqtt.md#check-a-room).

To leave an existing network deliberately on v40, select the power symbol and hold **✓** to enter standby. With **SETUP** highlighted in standby, hold **✓** for about ten seconds until the mesh icon clears. This preserves the local programme.

## If you need to reinstall the hub software

The `site` and `install` commands only work on a hub without existing bridge data. Both stop if they find a `.neostat` directory on partition 4. The installer creates it before replacing the boot partition, so an installation that fails partway can block the next attempt. Restoring the original boot files doesn’t remove it.

The hub’s IP address, its MAC address and the Zigbee2MQTT host’s IP address are all built into the installed image. Keep both DHCP reservations. If the hub gets a different address, its application won’t start and neoApp goes offline. If the Zigbee2MQTT host’s address changes, the hub refuses its connections. Putting the original address back fixes either.

There’s no command to remove the bridge data, change the addresses or upgrade an installed hub in this release. Keep the whole private directory, because the bridge data on the hub includes its room routes.

## If you need the original hub boot files

The restore command replaces the hub’s boot partition only. It leaves the bridge data on partition 4 and doesn’t undo thermostat firmware changes, restore radio pairing or return migrated rooms to neoApp. A migrated room needs the bridge for neoApp control. There’s no automated return to stock thermostat firmware in this release.

Boot the [maintenance card](../README.md#boot-the-neohub-from-the-card), [set the SSH address back to the card’s DHCP lease](hub.md#connect-to-the-hub) and check the backup against this hub.

```sh
./neozigbee restore-hub --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity"
```

After `Preflight passed`, the same command with `--write` restores the original boot partition.

```sh
./neozigbee restore-hub --ssh-config "$P/ssh" --folder "$P/backup" --key "$P/identity" --write
```

After `Internal boot partition readback passed` and a successful exit, disconnect power, remove the card, set both SW2 switches away from ON and restart the hub. The original software doesn’t provide the maintenance SSH service. I haven’t tested this restore on a physical hub.
