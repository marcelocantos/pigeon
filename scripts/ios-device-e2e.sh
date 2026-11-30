#!/usr/bin/env bash
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
#
# iOS physical-device oracle (🎯T76), the counterpart of
# scripts/android-device-e2e.sh. Builds the full `Pigeon` Swift product for
# iOS into a tiny app (e2e/ios-device-oracle), signs it with an existing
# development identity and wildcard profile (no portal changes), and runs
# it on a connected iPhone:
#
#   lan   fresh pairing with cmd/pigeon-android-fixture (a Go backend)
#         through a local relay on this Mac's LAN address, trusting the
#         relay's certificate explicitly; then an encrypted reconnect and
#         the fixture's ping / "echo: ping" / ack exchange.
#   live  the default RelayTLS (system roots) against $PIGEON_LIVE_RELAY
#         (default carrier-pigeon.fly.dev): verified by name, refused by
#         IPv4 address and as <ip>.sslip.io.
#
# Usage: scripts/ios-device-e2e.sh [lan|live|all]   (default all)
#
# Environment:
#   PIGEON_IOS_DEVICE    device UDID or name (default: the lab iPhone)
#   PIGEON_DEVICE_HOST   LAN address the device dials (default: this Mac's
#                        address on the default-route interface)
#   PIGEON_LIVE_RELAY    live relay host (default carrier-pigeon.fly.dev)
#   PIGEON_IOS_PROFILE   provisioning profile to sign with (default: a
#                        wildcard development profile that lists the device
#                        and whose certificate is in the keychain)
#
# The lab iPhone is shared: queue this behind other device jobs in the
# pueue lab group rather than running it directly, e.g.
#   pueue add --group lab --label 'pigeon iOS device oracle' -- \
#     env GOWORK=off bash scripts/ios-device-e2e.sh all
#   pueue wait <id>
# It also refuses a device that another owner holds in spyder, and holds
# its own spyder reservation from install to exit (spyder is required).
#
# A missing device, relay, fixture, identity, profile or spyder is a hard
# failure, never a skip. On a fresh install iOS asks for Local Network
# access; the script answers it with spyder's system-alert runner
# (otherwise tap Allow on the device and re-run).
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD

mode=${1:-all}
case "$mode" in lan|live|all) ;; *) echo "usage: $0 [lan|live|all]" >&2; exit 2 ;; esac

bundle_id=com.marcelocantos.pigeon.deviceoracle
device=${PIGEON_IOS_DEVICE:-00008110-0014182E0AC2801E}   # Minicades Test iPhone
live_host=${PIGEON_LIVE_RELAY:-carrier-pigeon.fly.dev}
oracle_dir=e2e/ios-device-oracle
build_dir=$oracle_dir/build
spyder_owner=pigeon-ios-device-e2e

tmp=$(mktemp -d)
relay_pid= fixture_pid= alert_pid= reserved=
cleanup() {
  [[ -z "$alert_pid" ]] || kill "$alert_pid" 2>/dev/null || true
  [[ -z "$fixture_pid" ]] || kill "$fixture_pid" 2>/dev/null || true
  [[ -z "$relay_pid" ]] || kill "$relay_pid" 2>/dev/null || true
  wait 2>/dev/null || true
  [[ -z "$reserved" ]] || spyder release "$device" --as "$spyder_owner" >/dev/null 2>&1 || true
  rm -rf "$tmp"
}
trap cleanup EXIT

# --- device ---------------------------------------------------------------
xcrun devicectl list devices --json-output "$tmp/devices.json" >/dev/null
# The device must be connected and paired: devicectl reports tunnel state
# "connected" or "disconnected" (paired, idle); "unavailable" is not usable.
state=$(plutil -extract result.devices json -o - "$tmp/devices.json" | python3 -c '
import json,sys
want=sys.argv[1]
for d in json.load(sys.stdin):
    hw=d.get("hardwareProperties",{}); props=d.get("deviceProperties",{})
    if want in (hw.get("udid"),d.get("identifier"),props.get("name")):
        print(d.get("connectionProperties",{}).get("pairingState",""),
              d.get("connectionProperties",{}).get("tunnelState",""),
              hw.get("platform",""))
        break
' "$device")
read -r pairing tunnel platform <<< "$state"
[[ "${platform:-}" == iOS && "${pairing:-}" == paired && "${tunnel:-}" != unavailable ]] || {
  echo "iOS device $device not connected and paired (state: ${state:-absent}); device oracle FAIL (not skipped)" >&2
  exit 1
}
echo "==> Device $device (pairing=$pairing tunnel=$tunnel)"

# --- build ------------------------------------------------------------------
# Missing iOS vendor libraries are built, not skipped (they take minutes).
[[ -d c/vendor/build-ios/xcframeworks/libsodium.xcframework ]] || make build-vendor-deps-ios
make amalgamate >/dev/null
(cd "$oracle_dir" && xcodegen generate --quiet)
xcodebuild -project "$oracle_dir/PigeonDeviceOracle.xcodeproj" -scheme PigeonDeviceOracle \
  -configuration Debug -destination 'generic/platform=iOS' -derivedDataPath "$build_dir" \
  CODE_SIGNING_ALLOWED=NO build -quiet
app="$build_dir/Build/Products/Debug-iphoneos/PigeonDeviceOracle.app"
[[ -x "$app/PigeonDeviceOracle" ]] || { echo "build produced no app at $app" >&2; exit 1; }

# --- sign -----------------------------------------------------------------
# Pick a development profile that lists the device and whose certificate is
# a valid signing identity here. Only wildcard profiles (application
# identifier TEAM.*) are considered, so no App ID is ever registered.
identities=$(security find-identity -v -p codesigning)
now=$(date -u +%Y-%m-%dT%H:%M:%SZ)
udid=$(plutil -extract result.devices json -o - "$tmp/devices.json" | python3 -c '
import json,sys
want=sys.argv[1]
for d in json.load(sys.stdin):
    hw=d.get("hardwareProperties",{})
    if want in (hw.get("udid"),d.get("identifier"),d.get("deviceProperties",{}).get("name")):
        print(hw.get("udid","")); break
' "$device")
profile= identity= team=
candidates=()
if [[ -n "${PIGEON_IOS_PROFILE:-}" ]]; then
  candidates=("$PIGEON_IOS_PROFILE")
else
  for p in "$HOME/Library/Developer/Xcode/UserData/Provisioning Profiles"/*.mobileprovision \
           "$HOME/Library/MobileDevice/Provisioning Profiles"/*.mobileprovision; do
    [[ -f "$p" ]] && candidates+=("$p")
  done
fi
for p in ${candidates[@]+"${candidates[@]}"}; do
  security cms -D -i "$p" > "$tmp/profile.plist" 2>/dev/null || continue
  appid=$(plutil -extract Entitlements.application-identifier raw "$tmp/profile.plist" 2>/dev/null) || continue
  [[ "$appid" == *.\* ]] || continue
  expires=$(plutil -extract ExpirationDate raw "$tmp/profile.plist")
  [[ "$expires" > "$now" ]] || continue
  plutil -extract ProvisionedDevices json -o - "$tmp/profile.plist" 2>/dev/null | grep -Fq "\"$udid\"" || continue
  i=0
  while plutil -extract "DeveloperCertificates.$i" raw "$tmp/profile.plist" > "$tmp/cert.b64" 2>/dev/null; do
    sha=$(base64 -d -i "$tmp/cert.b64" | shasum -a 1 | awk '{print toupper($1)}')
    if grep -q "$sha" <<< "$identities"; then
      profile=$p identity=$sha team=${appid%.\*}
      break 2
    fi
    i=$((i + 1))
  done
done
[[ -n "$profile" ]] || {
  echo "No wildcard development profile lists $udid with a keychain identity; set PIGEON_IOS_PROFILE (signing FAIL)" >&2
  exit 1
}
echo "==> Signing with $(plutil -extract Name raw "$tmp/profile.plist") ($team), identity $identity"
cp "$profile" "$app/embedded.mobileprovision"
cat > "$tmp/entitlements.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>application-identifier</key><string>$team.$bundle_id</string>
  <key>com.apple.developer.team-identifier</key><string>$team</string>
  <key>get-task-allow</key><true/>
</dict></plist>
EOF
# Nested code (frameworks, dylibs) is signed before the bundle.
while IFS= read -r nested; do
  codesign --force --sign "$identity" --timestamp=none "$nested"
done < <(find "$app" -mindepth 1 \( -name '*.dylib' -o -name '*.framework' \) -prune)
codesign --force --sign "$identity" --timestamp=none --entitlements "$tmp/entitlements.plist" "$app"
codesign --verify --deep --strict "$app"
echo "==> Signed $app"

# --- spyder: reservation -------------------------------------------------------
# Nothing touches the device before this. Another owner's reservation is a
# failure (re-queue in the pueue lab group), not something to wait out here.
command -v spyder >/dev/null && spyder status >/dev/null 2>&1 || {
  echo 'spyder daemon not reachable: cannot check or take the device reservation (FAIL)' >&2
  exit 1
}
alias=$(spyder resolve "$device" | plutil -extract alias raw -o - -)
holder=$(spyder reservations --json | python3 -c '
import json,sys
for r in json.load(sys.stdin) or []:
    if r.get("device") in sys.argv[1:]:
        print(r.get("owner","?")); break
' "$alias" "$device")
if [[ -n "$holder" && "$holder" != "$spyder_owner" ]]; then
  echo "$alias is reserved by $holder; not touching it (FAIL). Queue behind it: pueue add --group lab ..." >&2
  exit 1
fi
spyder reserve "$device" --as "$spyder_owner" --ttl 900 --note 'pigeon iOS device oracle' >/dev/null || {
  echo "could not reserve $alias in spyder (FAIL)" >&2
  exit 1
}
reserved=1
echo "==> Reserved $alias in spyder as $spyder_owner"

xcrun devicectl device install app --device "$device" "$app" >/dev/null
echo "==> Installed $bundle_id"

# --- lan: relay + fixture -------------------------------------------------
env_json='{'
if [[ "$mode" != live ]]; then
  host=${PIGEON_DEVICE_HOST:-}
  if [[ -z "$host" ]]; then
    iface=$(route -n get default | awk '/interface:/ { print $2 }')
    host=$(ipconfig getifaddr "$iface" || true)
  fi
  [[ -n "$host" && "$host" != 127.* ]] || { echo 'No LAN address for the relay; set PIGEON_DEVICE_HOST' >&2; exit 1; }
  read -r quic_port http_port <<< "$(python3 - <<'PY'
import socket
ports=[]
for typ in (socket.SOCK_DGRAM,socket.SOCK_STREAM):
 s=socket.socket(socket.AF_INET,typ);s.bind(('0.0.0.0',0));ports.append(s.getsockname()[1]);s.close()
print(*ports)
PY
)"
  go build -o "$tmp/relay" ./cmd/pigeon
  go build -o "$tmp/fixture" ./cmd/pigeon-android-fixture
  # The relay's generated certificate names the LAN address; the device and
  # the fixture trust exactly that certificate (verification stays on).
  PIGEON_TOKEN= "$tmp/relay" -port "$http_port" -quic-port "$quic_port" \
    -cert-san "$host" -cert-out "$tmp/relay-ca.pem" >"$tmp/relay.log" 2>&1 & relay_pid=$!
  for _ in {1..80}; do
    [[ ! -s "$tmp/relay-ca.pem" ]] || break
    kill -0 "$relay_pid" 2>/dev/null || { cat "$tmp/relay.log" >&2; exit 1; }
    sleep .25
  done
  [[ -s "$tmp/relay-ca.pem" ]] || { echo 'relay wrote no certificate' >&2; cat "$tmp/relay.log" >&2; exit 1; }
  "$tmp/fixture" -relay "https://$host:$quic_port" -relay-ca "$tmp/relay-ca.pem" \
    -control "0.0.0.0:0" >"$tmp/fixture.log" 2>&1 & fixture_pid=$!
  control=
  for _ in {1..80}; do
    control=$(sed -n 's/^CONTROL=0.0.0.0:\([0-9]*\)$/\1/p' "$tmp/fixture.log" | head -1)
    [[ -z "$control" ]] || break
    kill -0 "$fixture_pid" 2>/dev/null || { cat "$tmp/fixture.log" >&2; exit 1; }
    sleep .25
  done
  [[ -n "$control" ]] || { cat "$tmp/fixture.log" >&2; exit 1; }
  token=$(curl -fsS --max-time 40 "http://127.0.0.1:$control/token")
  # Every value below goes into JSON unescaped: allow only JSON-inert bytes.
  [[ "$token" =~ ^[A-Za-z0-9._:/+=-]+$ ]] || { echo "Fixture token empty or unexpected: $token" >&2; exit 1; }
  kill -0 "$relay_pid" 2>/dev/null || { cat "$tmp/relay.log" >&2; exit 1; }
  ca_b64=$(base64 -i "$tmp/relay-ca.pem" | tr -d '\n')
  env_json+="\"PIGEON_ORACLE_TOKEN\":\"$token\",\"PIGEON_ORACLE_CONTROL\":\"http://$host:$control\",\"PIGEON_ORACLE_RELAY_CA_B64\":\"$ca_b64\""
  echo "==> LAN relay https://$host:$quic_port (certificate names $host), fixture control :$control"
fi
if [[ "$mode" != lan ]]; then
  [[ "$live_host" =~ ^[A-Za-z0-9.-]+$ ]] || { echo "bad PIGEON_LIVE_RELAY: $live_host" >&2; exit 1; }
  [[ "$env_json" == '{' ]] || env_json+=','
  env_json+="\"PIGEON_ORACLE_LIVE_HOST\":\"$live_host\""
fi
env_json+='}'

if [[ -n "$reserved" ]]; then
  # A fresh install asks for Local Network access when the app first
  # dials the LAN. Answer only that alert; after the first grant there is
  # none, and this waiter times out harmlessly.
  spyder system-alert "$device" --tap Allow --title-contains 'local network' \
    --wait-ms 60000 --as "$spyder_owner" >"$tmp/alert.log" 2>&1 & alert_pid=$!
fi

echo "==> Launching the oracle on $device"
set +e
xcrun devicectl device process launch --device "$device" --console --terminate-existing \
  --environment-variables "$env_json" "$bundle_id" 2>&1 | tr -d '\r' | tee "$tmp/console.log"
set -e
if [[ -n "$alert_pid" ]]; then
  wait "$alert_pid" 2>/dev/null || true
  alert_pid=
  if grep -q '"tapped": *true' "$tmp/alert.log"; then
    echo "==> spyder allowed Local Network access"
  fi
fi

rc=0
grep -q '^IOS_ORACLE_DONE' "$tmp/console.log" || { echo 'Oracle did not finish (no IOS_ORACLE_DONE)' >&2; rc=1; }
if [[ "$mode" != live ]]; then
  if grep -q '^IOS_ORACLE_LAN_PASS$' "$tmp/console.log"; then
    wait "$fixture_pid" || { cat "$tmp/fixture.log" >&2; rc=1; }
    fixture_pid=
    grep -q '^DEVICE_ORACLE_PASS$' "$tmp/fixture.log" || rc=1
    cat "$tmp/fixture.log"
  else
    echo 'LAN check FAILED' >&2
    if grep -q 'Local Network access denied' "$tmp/console.log"; then
      echo "  iOS Local Network access for $bundle_id is not granted: tap Allow on the device" >&2
      echo "  (or: spyder system-alert '$device' --tap Allow), then re-run." >&2
    fi
    cat "$tmp/fixture.log" >&2
    rc=1
  fi
fi
if [[ "$mode" != lan ]]; then
  grep -q '^IOS_ORACLE_LIVE_PASS$' "$tmp/console.log" || { echo "LIVE check against $live_host FAILED" >&2; rc=1; }
fi
[[ $rc -eq 0 ]] && echo "iOS device oracle GREEN ($mode) on $device"
exit $rc
