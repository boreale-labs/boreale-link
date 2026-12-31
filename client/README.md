# The relay client

What another homebrew compiles to publish through the console's agent. How to
use it: [`docs/relay.md`](../docs/relay.md). A complete app:
[`examples/relay`](../examples/relay/).

```sh
client/export.sh path/to/your-app/client
```

copies the sources and the licence into a folder of your project. Compile every
`.c` there with libnx and put the folder on the include path. Nothing else of
boreale-link is needed.

The sources live in [`source/`](../source/); run the script again to take a
newer version. They are **GPLv3 or later**, so an app that includes them must be
distributed under a GPL-compatible licence, with its source.
