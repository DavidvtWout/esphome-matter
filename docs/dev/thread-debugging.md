### OpenThread Border Router (OTBR)

If your border router runs the Service Registration Protocol (SRP) server, use `ot-ctl srp server host` to find the
ESPHome device's IPv6 addresses. Ignore records marked `deleted: true`.

```
# ot-ctl srp server host
<esphome-device-name>.default.service.arpa.
    deleted: false
    addresses: [fd87:...]
    lease: 7200
    key-lease: 680400
    remaining lease: 6848.955
    remaining key-lease: 682048.955
```

Run `ot-ctl srp server service` to list registered services. For each fabric, look for the `CompressedFabricId` and
`NodeId` from the ESPHome startup log. Each is a 16-digit hexadecimal number without the `0x` prefix. The following
example shows a commissioned device with the ESPHome API enabled.

```
# ot-ctl srp server service
<compressed-fabric-id>-<node-id>._matter._tcp.default.service.arpa.
    subtypes: _I<compressed-fabric-id>
    port: 5540
    TXT: [...]
    host: <esphome-device-name>.default.service.arpa.
    addresses: [fd87:...]
    ...
<esphome-device-name>._esphomelib._tcp.default.service.arpa.
    port: 6053
    ...
```

An uncommissioned device advertises `_matterc._udp` while its commissioning window is open.

```
# ot-ctl srp server service
<esphome-device-name>._esphomelib._tcp.default.service.arpa.
    port: 6053
    ...
<something>._matterc._udp.default.service.arpa.
    ...
```

To check what the controller can discover, run `avahi-browse -rt _matter._tcp` on the controller's network. If the
service is registered on OTBR but missing from mDNS, check that OTBR's SRP Advertising Proxy is enabled.

### Commissioned devices after reboot

If ESPHome reconnects but the Matter controller still shows the device as offline, check the startup log at `DEBUG`
level and the SRP records above.

1. Look for `ThreadConnectivityChange: established` under `matter.event`. This means the device has joined the Thread
   network. The `Thread role changed to` message shows its current role.
2. Look for `DnssdInitialized` under `matter.event`. CHIP can start looking up the controller as soon as OpenThread
   finds an SRP server. This message can appear before the server accepts the device's own services.
3. Check for an active `_matter._tcp` service for each stored fabric. If only `_esphomelib._tcp` appears, check the
   `chip` log tag for `SRP update error` messages. The ESPHome API can be reachable while Matter discovery still fails.

ESPHome manages the OpenThread stack and SRP client. The Matter component disables `CONFIG_ESP_MATTER_ENABLE_OPENTHREAD`
to avoid initializing a second stack. In esp-matter 1.6, this also skips startup advertisements for stored fabrics, so
the component schedules `DnssdServer::StartServer()` after `esp_matter::start()` succeeds. connectedhomeip adds these
services to the SRP host that ESPHome has set up.

After switching from Wi-Fi to Thread, controllers may retain the old address or subscription. Check the new IPv6 service
records and confirm the controller reconnects.
