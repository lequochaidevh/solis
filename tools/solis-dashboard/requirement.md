
```sh
git -C third-party/uWebSockets submodule update --init --recursive

npm pack mermaid@10.9.1 && \
tar -xzf mermaid-10.9.1.tgz package/dist/mermaid.min.js && \
mv package/dist/mermaid.min.js tools/solis-dashboard/ui/mermaid.min.js && \
rm -rf package mermaid-10.9.1.tgz && \
head -c 60 tools/solis-dashboard/ui/mermaid.min.js
```