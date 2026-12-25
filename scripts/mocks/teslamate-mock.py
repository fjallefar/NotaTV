# Fake TeslaMate for UI tests: a tiny MQTT 3.1.1 broker on 127.0.0.1 that publishes made-up cars.
# Usage: NCARS=3 python3 scripts/mocks/teslamate-mock.py 18830   (then tesla_host=127.0.0.1, tesla_port=18830,
# TVSHELL_TESLA_NOSCAN=1, and the test script o:app:tesla). Never point the tests at a real TeslaMate.
import socket, sys, threading, json, os
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 18830
NCARS = int(os.environ.get("NCARS", "2"))
route = json.dumps({"destination": "Tivoli, Vesterbrogade 3", "minutes_to_arrival": 23.4, "miles_to_arrival": 11.2,
                    "energy_at_arrival": 61, "traffic_minutes_delay": 4})
CARS = {
 1: dict(display_name="Lyn", model="Y", trim_badging="74D", exterior_color="PearlWhite", wheel_type="Induction20",
         state="charging", since="2026-11-29T12:10:00Z", battery_level="64", usable_battery_level="63", charge_limit_soc="80",
         rated_battery_range_km="312.4", ideal_battery_range_km="330.1", est_battery_range_km="290.0", plugged_in="true",
         charger_power="11", charge_energy_added="18.4", time_to_full_charge="1.25", charger_actual_current="16",
         charger_phases="3", charger_voltage="231", charge_current_request="16", charge_current_request_max="16",
         charge_port_door_open="true", inside_temp="19.5", outside_temp="4.0", is_climate_on="false", is_preconditioning="false",
         locked="true", sentry_mode="false", doors_open="false", windows_open="false", trunk_open="false", frunk_open="false",
         is_user_present="false", center_display_state="3", tpms_pressure_fl="2.9", tpms_pressure_fr="2.9",
         tpms_pressure_rl="2.8", tpms_pressure_rr="2.9", tpms_soft_warning_fl="false", tpms_soft_warning_fr="false",
         tpms_soft_warning_rl="false", tpms_soft_warning_rr="false", geofence="Hjemme", latitude="55.6761", longitude="12.5683",
         heading="182", elevation="14", shift_state="P", odometer="48213.6", version="2025.38.4", update_available="true",
         update_version="2025.44.2", healthy="true"),
 2: dict(display_name="Sky", model="3", trim_badging="P74D", exterior_color="MidnightCherryRed", wheel_type="Stiletto20",
         state="driving", since="2026-11-29T13:40:00Z", battery_level="47", usable_battery_level="46", charge_limit_soc="90",
         rated_battery_range_km="221.0", plugged_in="false", charge_port_door_open="false", speed="82", power="24",
         inside_temp="21.0", outside_temp="3.5", is_climate_on="true", locked="true", sentry_mode="false", doors_open="false",
         windows_open="false", trunk_open="false", frunk_open="false", is_user_present="true", center_display_state="2",
         tpms_pressure_fl="2.9", tpms_pressure_fr="2.8", tpms_pressure_rl="2.3", tpms_pressure_rr="2.9",
         tpms_soft_warning_rl="true", geofence="", latitude="55.6505", longitude="12.5400", heading="45", elevation="8",
         shift_state="D", odometer="91420", version="2025.38.4", healthy="true", active_route=route),
 3: dict(display_name="Gamle", model="S", exterior_color="SolidBlack", state="asleep", since="2026-11-28T22:00:00Z",
         battery_level="12", charge_limit_soc="80", rated_battery_range_km="48", plugged_in="false", locked="false",
         doors_open="true", driver_front_door_open="true", trunk_open="true", geofence="Arbejde", latitude="55.70", longitude="12.55",
         odometer="201000", version="2024.20.1", healthy="false"),
}
def enc_len(n):
    out = bytearray()
    while True:
        b = n % 128; n //= 128
        out.append(b | (0x80 if n else 0))
        if not n: return bytes(out)
def pkt(t, body): return bytes([t]) + enc_len(len(body)) + body
def s(x): x = x.encode(); return len(x).to_bytes(2, "big") + x
def read_pkt(c):
    h = c.recv(1)
    if not h: return None, None
    m, n, sh = 1, 0, 0
    while True:
        b = c.recv(1)[0]; n += (b & 127) * m; m *= 128
        if not b & 128: break
    body = b""
    while len(body) < n: body += c.recv(n - len(body))
    return h[0], body
def client(c):
    try:
        while True:
            t, b = read_pkt(c)
            if t is None: break
            k = t & 0xF0
            if k == 0x10: c.sendall(pkt(0x20, b"\x00\x00"))
            elif k == 0x80:
                c.sendall(pkt(0x90, b[:2] + b"\x00"))
                for cid, kv in list(CARS.items())[:NCARS]:
                    for key, v in kv.items(): c.sendall(pkt(0x31, s(f"teslamate/cars/{cid}/{key}") + v.encode()))
            elif k == 0xC0: c.sendall(pkt(0xD0, b""))
            elif k == 0xE0: break
    except Exception as e: print("client:", e, file=sys.stderr)
    c.close()
srv = socket.socket(); srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("127.0.0.1", PORT)); srv.listen(5)
while True:
    c, _ = srv.accept(); threading.Thread(target=client, args=(c,), daemon=True).start()
