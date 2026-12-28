```sh
SOLIS_LOG_LEVEL=debug CORE_LOG_MODULE="pad,packet" \
    ./tools/solis-launch timersrc interval-ms=1000 message="HELLO_SOLIS" \
    ! tee name=t \
    t. ! queue ! consolesink name=raw_out \
    t. ! queue ! textaffix prefix="[MODIFIED] " ! consolesink name=core-log
```