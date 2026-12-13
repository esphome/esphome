# Sourced by the i23322 runners. Env: ADDR (device IP), API_KEY (Noise key, unset for plaintext), PY (a python with
# aioesphomeapi, aiosendspin 11 and numpy), MIC (macOS input name for the acoustic monitor; unset skips it).
# Output files go to the current directory; run from a scratch directory.
U=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd); S=$(dirname "$U")
PY=${PY:-python3}; : "${ADDR:?set ADDR to the device IP}"
export API_KEY PYTHONPATH=$S
now() { $PY -c 'import time;print(f"{time.time():.3f}")'; }
apilog() { $PY "$S/ble_conn_interval/apilogcap.py" "$ADDR" "$1" "$2"; }  # SECONDS OUT
serve() { $PY "$U/ssserve.py" "ws://$ADDR:8928/sendspin" "$@"; }
mic() { [ -z "$MIC" ] || "$U/micrec.sh" "$MIC" "$1" "$2" > /dev/null 2>&1; }  # SECONDS OUT.wav
tones() { [ -z "$MIC" ] || $PY "$U/tonetrace.py" "$@"; }
press() { $PY "$S/api_button.py" "$ADDR" "${API_KEY:--}" press "$1" > /dev/null; }
