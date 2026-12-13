
```sh
./tools/solis-inspect udpsrc
Plugin Details:
  Name         : udpsrc
  Filename     : /home/devh/Desktop/knowledge-acquisition/linux/projects/solis/build/plugins/udpsrc.so
  Version      : 0.0.1
  Description  : Receives SOLIS packets over UDP and pushes zero-copy payloads downstream
  Author       : SOLIS Core Team
  API Version  : 1

Properties (4):
  address            (string, default: "0.0.0.0")
      Local IPv4 interface address to bind to
  port               (int, default: 5000)
      Local UDP port to listen on (1-65535)
  reuse-addr         (bool, default: true)
      Enable SO_REUSEADDR and SO_REUSEPORT
  rcvbuf-size        (int, default: 2097152)
      Socket SO_RCVBUF size in bytes
```

```sh
./tools/solis-inspect udpsink
Plugin Details:
  Name         : udpsink
  Filename     : /home/devh/Desktop/knowledge-acquisition/linux/projects/solis/build/plugins/udpsink.so
  Version      : 0.0.1
  Description  : Sends SOLIS packets over UDP using zero-copy scatter-gather framing
  Author       : SOLIS Core Team
  API Version  : 1

Properties (2):
  host               (string, default: "127.0.0.1")
      Destination IPv4 address or hostname
  port               (int, default: 5000)
      Destination UDP port (1-65535)
```

#### Client
```sh
SOLIS_LOG_LEVEL=info ./tools/solis-launch udpsrc port=5000 ! textaffix prefix=[UDP] ! tee name=textappendtee \
textappendtee. ! consolesink \
textappendtee. ! textaffixsink
```
#### Server
```sh
SOLIS_LOG_LEVEL=info ./tools/solis-launch timersrc interval_ms=500 message=hello_solis ! udpsink host=127.0.0.1 port=5000
```