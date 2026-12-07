

mkdir -p build/plugins

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/identity.cpp -o build/plugins/libsolis_identity.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/timer_src.cpp -o build/plugins/libsolis_timer_src.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/queue.cpp -o build/plugins/libsolis_queue.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/console_sink.cpp -o build/plugins/libsolis_console_sink.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/taggerlog_sink.cpp -o build/plugins/libsolis_taggerlog_sink.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/tee.cpp -o build/plugins/libsolis_tee.so

g++ -std=c++17 -pthread -fPIC -shared -fvisibility=hidden -I./include ./plugins/core-elements/tagger.cpp -o build/plugins/libsolis_tagger.so

g++ -std=c++17 -pthread -I./include -I./ ./tools/solis-inspect/main.cpp -ldl -o build/solis-inspect

g++ -std=c++17 -pthread -I./include -I./ ./tools/solis-launch/main.cpp -ldl -o build/solis-launch

g++ -std=c++17 -pthread -I./include -I./ ./examples/app_with_parse.cpp -ldl -o build/app_with_parse


echo -e "\n\n\t Run solis-inspectsolis-inspect \n\n"
./build/solis-inspect

echo -e "\n\n\t Run example (4times) \n\n"
./build/app_with_parse

echo -e "\n\n\t Run solis-launch (forever) \n\n"
./build/solis-launch timer-src interval_ms=500 message=DATA ! tee name=t ! queue ! console-sink name=c1 t. \
    ! queue ! tagger prefix=[HDR]_ suffix=_[OK] \
    ! tagger prefix=[BIG_DATA]_ suffix=_[GOOD] \
    ! taggerlogsink
# ./build/solis-launch timer-src interval_ms=500 message=SOLIS_TEE ! tee name=t ! queue ! console-sink name=cons1 t. ! queue ! identity ! console-sink
