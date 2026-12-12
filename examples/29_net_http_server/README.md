# 29_net_http_server

A web page from the board. `GET /` shows the uptime, the chip temperature and the LED;
`/led/on`, `/led/off` and `/led/toggle` switch the LED and redirect back. One request at a
time, no keep-alive, a few hundred bytes of RAM.

## What it shows

- **HTTP as a TCP service**: take one connection from the port, collect the request until
  the blank line, route on the request line, assemble the reply, drain it across passes,
  close. net's `HttpText` does the parsing that has to be right (request line,
  header end); the server is the forty lines around it. The connection's deadline moves
  with progress in either direction, so a slow peer is not cut off in the middle of a
  reply and a stalled one is dropped after `RequestTimeout`.
- **`Kvasir::Net::TextWriter`**: a fixed buffer that assembles the reply and never
  overruns.
- **`PortClass::service`** for a port that answers one small request at a time and should
  never reserve the pool's bulk resources; named once (`HttpPortClass`) for both the
  service's declaration and the `node.tcp(HttpPort, ...)` call.
- **A page that is a flash constant**; only the numbers are written at run time. The
  temperature is `HW::Adc::toDeciCelsius`'s signed tenths, so a cold board reads `-3.2`.
- **The LED has one owner on every board**: `HW::LedPinConfig` in the Startup list is what
  lets `/led/*` drive `Pin::led` on the radio boards too (`NetPinConfig` owns the link's
  pins only), and the `LinkLed` shows the link as in `26_net_hello`.

## Wiring

As `26_net_hello`.

## Expected

`http://kvasir-example.local/` in a browser: a page with the uptime, the temperature and
three LED buttons. `curl http://kvasir-example.local/led/toggle -L` toggles it from a
script. The log: the board banner, `29_net_http_server: http://kvasir-example.local/ (port
80), stats every 10s`, then `http: GET /` per request and every 10 s `http: 3 requests,
led true`.
