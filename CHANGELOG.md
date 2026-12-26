# Changelog

## [0.4.0](https://github.com/boreale-labs/boreale-link/compare/v0.3.0...v0.4.0) (2026-12-26)


### 🚀 Features

* **agent:** count a homebrew for the account it was given to ([#109](https://github.com/boreale-labs/boreale-link/issues/109)) ([ddd857a](https://github.com/boreale-labs/boreale-link/commit/ddd857a3ab7b4145310c0a0b1fb53084ff3a792a))
* **agent:** leave life marks on the card to date a freeze ([#127](https://github.com/boreale-labs/boreale-link/issues/127)) ([2a1bf1a](https://github.com/boreale-labs/boreale-link/commit/2a1bf1a7df5ec34ad3bd2030561bb2103a8568c8))
* **agent:** make the console id from the NAND so a reinstall keeps it ([#89](https://github.com/boreale-labs/boreale-link/issues/89)) ([19de457](https://github.com/boreale-labs/boreale-link/commit/19de457ab0a04a1ad62d9c82381157fd5f9133e6))
* **agent:** publish where the agent's version comes from and its newest release ([#104](https://github.com/boreale-labs/boreale-link/issues/104)) ([4054e7a](https://github.com/boreale-labs/boreale-link/commit/4054e7aaeb9513aad36ca303b2186a1ae9b2897b))
* **agent:** refuse retained orders when the console clock is doubtful ([#90](https://github.com/boreale-labs/boreale-link/issues/90)) ([1e8354f](https://github.com/boreale-labs/boreale-link/commit/1e8354f338e67795c30795dfecf903854f9a7226))
* **agent:** say which releases of the agent, the apps and Home Assistant work together ([#105](https://github.com/boreale-labs/boreale-link/issues/105)) ([2bef168](https://github.com/boreale-labs/boreale-link/commit/2bef168b40020b6a23d592a640b801f3891c795a))
* **cache:** forget the icon and name of a game that changed under one ID ([#99](https://github.com/boreale-labs/boreale-link/issues/99)) ([8629268](https://github.com/boreale-labs/boreale-link/commit/862926828492465cff5949475a55bc1b0febc0fc))
* **compat:** know PlayShelf under its next module id, pulka ([#108](https://github.com/boreale-labs/boreale-link/issues/108)) ([3636e5f](https://github.com/boreale-labs/boreale-link/commit/3636e5f769f0a4f4f0af190a2aacc6c30feb44ee))
* **core:** firmware policy by platform, with a frozen Switch 2 table ([#80](https://github.com/boreale-labs/boreale-link/issues/80)) ([45a4896](https://github.com/boreale-labs/boreale-link/commit/45a4896e8c56c5da33d1dbbffe16bd3eed7561fa))
* **http:** bound every wait, retry lost connections, conditional requests ([#85](https://github.com/boreale-labs/boreale-link/issues/85)) ([74ce263](https://github.com/boreale-labs/boreale-link/commit/74ce2631f1aede8f59a4a54f192d1af5cbcbfa93))
* **playguard:** accept firmware 23.6.0 as verified ([#78](https://github.com/boreale-labs/boreale-link/issues/78)) ([ad948c2](https://github.com/boreale-labs/boreale-link/commit/ad948c24000f70c2fbec35c3f0b461a127fa9444))
* **playguard:** tell the app when the console's PIN screen is about to open ([#106](https://github.com/boreale-labs/boreale-link/issues/106)) ([bcce9e4](https://github.com/boreale-labs/boreale-link/commit/bcce9e43e6cfaa3511688997f3c13bb74a7fed9b))
* **probe:** a screen to tick the trials, follow results and read a report ([#88](https://github.com/boreale-labs/boreale-link/issues/88)) ([1722ca7](https://github.com/boreale-labs/boreale-link/commit/1722ca7042cfa213568cbb752ac2b7b059e4c4f5))
* **probe:** add a read-only console probe for the Switch 2 ([#81](https://github.com/boreale-labs/boreale-link/issues/81)) ([51f9593](https://github.com/boreale-labs/boreale-link/commit/51f959381d76c72f3b002ca8afd94c89eda15f50))
* **probe:** add a services table with what each is for to the report ([#94](https://github.com/boreale-labs/boreale-link/issues/94)) ([9b9d815](https://github.com/boreale-labs/boreale-link/commit/9b9d815a7d10fd146da3a02bc394224041fbb790))
* **probe:** add the homebrew facts, a logo and an about page ([#95](https://github.com/boreale-labs/boreale-link/issues/95)) ([adc5ac7](https://github.com/boreale-labs/boreale-link/commit/adc5ac70f737fbc119d6432c698f693d445d007a))
* **probe:** add the plugin trials T17 to T19 and five log levels ([#84](https://github.com/boreale-labs/boreale-link/issues/84)) ([8e08307](https://github.com/boreale-labs/boreale-link/commit/8e0830766e6895575ffbeea9118fec2a8b3f6f46))
* **probe:** draw the screen as a dark panel and cut out a trial that did not come back ([#92](https://github.com/boreale-labs/boreale-link/issues/92)) ([70128c3](https://github.com/boreale-labs/boreale-link/commit/70128c31eb799f1b97344947002d8f1d72133541))
* **probe:** enrich the report, keep dated copies and read the last one on the console ([#93](https://github.com/boreale-labs/boreale-link/issues/93)) ([de62878](https://github.com/boreale-labs/boreale-link/commit/de628785e270c4fb2407aca3af22e07a692334d5))
* **probe:** measure a direct wireless link between two consoles ([#102](https://github.com/boreale-labs/boreale-link/issues/102)) ([2dc1c47](https://github.com/boreale-labs/boreale-link/commit/2dc1c47d1bf4a11253ce8cb9e3f17e15c3f56113))
* **probe:** try the HOME-button LED and the HOME block (T20, T21) ([#86](https://github.com/boreale-labs/boreale-link/issues/86)) ([861acd6](https://github.com/boreale-labs/boreale-link/commit/861acd65648c44b4517ba4d23256e5852a18a5c6))
* **release:** publish the agent and the probe with their version ([#101](https://github.com/boreale-labs/boreale-link/issues/101)) ([4a37feb](https://github.com/boreale-labs/boreale-link/commit/4a37febe2e0635990411a986315042dafdb7822a))


### 🐞 Bug Fixes

* **agent:** come back when whoever stopped it is gone ([#121](https://github.com/boreale-labs/boreale-link/issues/121)) ([10432f5](https://github.com/boreale-labs/boreale-link/commit/10432f5545722fc474b9373f50b5d8f12be563b4))
* **agent:** drop PlayGuard's documents with its session ([#118](https://github.com/boreale-labs/boreale-link/issues/118)) ([5a9d67c](https://github.com/boreale-labs/boreale-link/commit/5a9d67c155cda20f7f7149f1514037043b274b25))
* **agent:** keep only real slow reads, and tell the former id once per start ([#114](https://github.com/boreale-labs/boreale-link/issues/114)) ([4b5ccb3](https://github.com/boreale-labs/boreale-link/commit/4b5ccb3c3f722c3faa798bc205c461a2dadca638))
* **agent:** keep the broker's address and the console's id out of the journal ([#103](https://github.com/boreale-labs/boreale-link/issues/103)) ([27dfe69](https://github.com/boreale-labs/boreale-link/commit/27dfe69766142e72509244408798fd6daf65c984))
* **agent:** keep the day's work when the link is off or down ([#120](https://github.com/boreale-labs/boreale-link/issues/120)) ([8e081ef](https://github.com/boreale-labs/boreale-link/commit/8e081efd52a38e8a0929820bcf99b137546e4618))
* **agent:** let the agent offer bl:link and read the clocks and region ([#100](https://github.com/boreale-labs/boreale-link/issues/100)) ([76823f2](https://github.com/boreale-labs/boreale-link/commit/76823f2ffe3a78d6019426df06f4238e7c9eff78))
* **agent:** lose neither a settings file being replaced nor a publication ([#124](https://github.com/boreale-labs/boreale-link/issues/124)) ([9bd6be7](https://github.com/boreale-labs/boreale-link/commit/9bd6be7339d0b791ff67587ef42363dcc6b3f046))
* **agent:** take every waiting order, and keep the records of other versions ([#125](https://github.com/boreale-labs/boreale-link/issues/125)) ([443e8a5](https://github.com/boreale-labs/boreale-link/commit/443e8a59133277284e8243dd925b05e48c17076f))
* **agent:** tell whose records are the last without the clock ([#126](https://github.com/boreale-labs/boreale-link/issues/126)) ([ed69580](https://github.com/boreale-labs/boreale-link/commit/ed69580a95ed4e0c522b07c86b300df1d9dc5713))
* **ci:** clear the CodeQL alerts on the kit checkout and file checks ([#82](https://github.com/boreale-labs/boreale-link/issues/82)) ([1ea505b](https://github.com/boreale-labs/boreale-link/commit/1ea505b0a25b5030ace16c712ecc1ac63707fda7))
* **core:** raise the firmware gate to set:sys on the Switch 2 ([#97](https://github.com/boreale-labs/boreale-link/issues/97)) ([5e7f167](https://github.com/boreale-labs/boreale-link/commit/5e7f1674b344ed8277b04baf550980a3465626b8))
* **mqtt:** stop reading when a message's handler loses the connection ([#116](https://github.com/boreale-labs/boreale-link/issues/116)) ([a424519](https://github.com/boreale-labs/boreale-link/commit/a42451967697013fd4e5df7d94de2300a64b03f6))
* **probe:** name the capture service caps:a, not capsa ([#91](https://github.com/boreale-labs/boreale-link/issues/91)) ([59c9c61](https://github.com/boreale-labs/boreale-link/commit/59c9c61d37eaf18ddfde7da7fc57707472d980b0))
* **probe:** trust set:sys for the firmware gates and skip the call that ends the process ([#96](https://github.com/boreale-labs/boreale-link/issues/96)) ([8d505db](https://github.com/boreale-labs/boreale-link/commit/8d505db9231596a05fb9e506c9092b3b19d0d566))
* **rules:** keep the limits Home Assistant sets while a weekly limit or the pauses are on ([#113](https://github.com/boreale-labs/boreale-link/issues/113)) ([a99a03c](https://github.com/boreale-labs/boreale-link/commit/a99a03ce2f799b2db40b5f903172b58a23b84b94))
* **rules:** keep the right day and the right limit at the edges ([#123](https://github.com/boreale-labs/boreale-link/issues/123)) ([a414906](https://github.com/boreale-labs/boreale-link/commit/a414906e485ce15af66ee4a4084e6972f96ea829))
* **sync:** count extra time from the parent's limit, not from a pause ([#119](https://github.com/boreale-labs/boreale-link/issues/119)) ([6d3bfd9](https://github.com/boreale-labs/boreale-link/commit/6d3bfd9a91424954f5fa991059157ba1003dee64))
* **sync:** keep the "time's up" alarm on while the console only warns ([#110](https://github.com/boreale-labs/boreale-link/issues/110)) ([e5b1f5b](https://github.com/boreale-labs/boreale-link/commit/e5b1f5b61e5b3687170df6459fe79b34a7650076))
* **sync:** never carry out an order twice when its clearing is lost ([#117](https://github.com/boreale-labs/boreale-link/issues/117)) ([7da62fb](https://github.com/boreale-labs/boreale-link/commit/7da62fb6094faa1744e06e7f46e4a69984efbe19))
* **sync:** remember the orders done over a restart ([#122](https://github.com/boreale-labs/boreale-link/issues/122)) ([65d6ce9](https://github.com/boreale-labs/boreale-link/commit/65d6ce9b9bc8069284f49560d8dc9df68c6b1341))


### ✨ Polish

* **agent:** send unchanged state documents at the 5-minute heartbeat ([#76](https://github.com/boreale-labs/boreale-link/issues/76)) ([4786ac1](https://github.com/boreale-labs/boreale-link/commit/4786ac10713a9a8e72366ecfd41bdebd91e7b460))


### 🧰 Other

* **agent:** drop the unused csrng service and document services and stacks ([#83](https://github.com/boreale-labs/boreale-link/issues/83)) ([721a684](https://github.com/boreale-labs/boreale-link/commit/721a684f7a88fbbd9313558b80c92d9c8da53d7b))


### 📚 Documentation

* **readme:** plain technical terms for developers ([#112](https://github.com/boreale-labs/boreale-link/issues/112)) ([f876fdb](https://github.com/boreale-labs/boreale-link/commit/f876fdb83566b00306e4243824164793f4aedc99))
* **readme:** show the way from the console to the home ([#111](https://github.com/boreale-labs/boreale-link/issues/111)) ([239a7e7](https://github.com/boreale-labs/boreale-link/commit/239a7e786521a8043070ba1815433c6b08ebe44e))

## [0.3.0](https://github.com/boreale-labs/boreale-link/compare/v0.2.0...v0.3.0) (2026-12-15)


### 🚀 Features

* **agent:** accept pause intervals down to 2 minutes ([#53](https://github.com/boreale-labs/boreale-link/issues/53)) ([356cd80](https://github.com/boreale-labs/boreale-link/commit/356cd80a7f53d42b0f5b4849063e2eb6075c7e9e))
* **agent:** journal levels, line format and rotating file ([#54](https://github.com/boreale-labs/boreale-link/issues/54)) ([0089f8f](https://github.com/boreale-labs/boreale-link/commit/0089f8f56cba15e8a97879ef666bdc01c0240e7b))
* **agent:** publish the agent's full build next to its version ([#49](https://github.com/boreale-labs/boreale-link/issues/49)) ([b26cd8a](https://github.com/boreale-labs/boreale-link/commit/b26cd8aa5fc2d0c432c0ad06f1649e9b913e9a5b))
* **agent:** publish when PlayGuard last opened and closed ([#64](https://github.com/boreale-labs/boreale-link/issues/64)) ([56cd9c8](https://github.com/boreale-labs/boreale-link/commit/56cd9c8aedf84e6542fc8a41796c123acac4b977))
* **agent:** run the agent on a desktop against a made-up console ([#63](https://github.com/boreale-labs/boreale-link/issues/63)) ([d3e7591](https://github.com/boreale-labs/boreale-link/commit/d3e7591a3c7244102572b2bc52164745efa96c74))
* **log:** five journal levels, Warn and Verbose settable ([#55](https://github.com/boreale-labs/boreale-link/issues/55)) ([2016b6e](https://github.com/boreale-labs/boreale-link/commit/2016b6e50a90f735f75b785dae9f5a7aef119d24))
* **log:** instrument the agent and the library on all five levels ([#56](https://github.com/boreale-labs/boreale-link/issues/56)) ([762d234](https://github.com/boreale-labs/boreale-link/commit/762d234faf8dfd5d29585c69548a4b0d452f7a35))
* **playguard:** turn remote timer orders, the report and the serial number on by default ([#48](https://github.com/boreale-labs/boreale-link/issues/48)) ([a27a7da](https://github.com/boreale-labs/boreale-link/commit/a27a7da3e04031cb79fc9cbe77c58ac4c3f1c22d))
* **sync:** expire retained one-shot orders ([#66](https://github.com/boreale-labs/boreale-link/issues/66)) ([5c06d50](https://github.com/boreale-labs/boreale-link/commit/5c06d50f8f33197ee39ba4bd13bfba56ad150b5b))
* **sync:** publish each account's time in the week document ([#58](https://github.com/boreale-labs/boreale-link/issues/58)) ([8e1b31f](https://github.com/boreale-labs/boreale-link/commit/8e1b31fc9593d507443d49ee71853a9f818d478d))


### 🐞 Bug Fixes

* **agent:** bound the omm read so a silent service stops ageing every figure ([#59](https://github.com/boreale-labs/boreale-link/issues/59)) ([5df39ee](https://github.com/boreale-labs/boreale-link/commit/5df39ee44f893d6d6cd247133832f0705e5815a9))
* **agent:** carry a build's whole version through the IPC services ([#60](https://github.com/boreale-labs/boreale-link/issues/60)) ([430c5bd](https://github.com/boreale-labs/boreale-link/commit/430c5bdeab16640638e96a52cffcadd80703a757))
* **agent:** check versions by default, give SNTP its UDP buffers ([#46](https://github.com/boreale-labs/boreale-link/issues/46)) ([1547a59](https://github.com/boreale-labs/boreale-link/commit/1547a59bc7582975cbead3cf130c42ae27b4499f))
* **agent:** fix the app version, the limit block and the time played ([#45](https://github.com/boreale-labs/boreale-link/issues/45)) ([becd64d](https://github.com/boreale-labs/boreale-link/commit/becd64d64047f04cf2303caadd0c16709a9d700a))
* **agent:** keep the pause reminder until the console's written minute ([#51](https://github.com/boreale-labs/boreale-link/issues/51)) ([b490ace](https://github.com/boreale-labs/boreale-link/commit/b490ace72fd5ba595f5963b3fd15f664f3b1b98f))
* **agent:** keep today's extra time on top of the rules ([#52](https://github.com/boreale-labs/boreale-link/issues/52)) ([6efd4b7](https://github.com/boreale-labs/boreale-link/commit/6efd4b7c485104e0e586a753649ded575ff4a507))
* **agent:** leave the console's sleep out of a read's duration ([#69](https://github.com/boreale-labs/boreale-link/issues/69)) ([31832a7](https://github.com/boreale-labs/boreale-link/commit/31832a7181ff3e33b49f36e380d181bb6eb0f189))
* **agent:** publish the readable clock and log why the other is not ([#57](https://github.com/boreale-labs/boreale-link/issues/57)) ([2782cb3](https://github.com/boreale-labs/boreale-link/commit/2782cb3c7b029aeef37fe3163e8c6dac6842b0fd))
* **agent:** read the app's version from its registry file ([#50](https://github.com/boreale-labs/boreale-link/issues/50)) ([d265f18](https://github.com/boreale-labs/boreale-link/commit/d265f185137c4d053edda540114da1d16c77a35a))
* **agent:** rename the performance mode that shadowed the omm one ([#62](https://github.com/boreale-labs/boreale-link/issues/62)) ([0c0cd5f](https://github.com/boreale-labs/boreale-link/commit/0c0cd5f0d30e528464be0aefea270978bdb0118b))
* **agent:** say the sleeps whose threads kept running ([#71](https://github.com/boreale-labs/boreale-link/issues/71)) ([ac2c914](https://github.com/boreale-labs/boreale-link/commit/ac2c914662accb3e7bcd4a682f7e6eb64333db70))
* **agent:** tell what fails right after a wake in Info, not as a warning ([#70](https://github.com/boreale-labs/boreale-link/issues/70)) ([6f41d91](https://github.com/boreale-labs/boreale-link/commit/6f41d918b06c9629b678b13655e3aa02d6812543))
* **playguard:** fall back to the play log when the timer is off ([#47](https://github.com/boreale-labs/boreale-link/issues/47)) ([2f70907](https://github.com/boreale-labs/boreale-link/commit/2f70907599afaf403a6fcbadb4a447cd6405e0fd))
* **sync:** rename the clock flags that shadowed an outer name ([#61](https://github.com/boreale-labs/boreale-link/issues/61)) ([ee45996](https://github.com/boreale-labs/boreale-link/commit/ee4599607576ae9e4a255708fb28c866ba33bab0))


### 🧰 Other

* **repo:** point repository references to boreale-labs ([#73](https://github.com/boreale-labs/boreale-link/issues/73)) ([1ef51f9](https://github.com/boreale-labs/boreale-link/commit/1ef51f97c82507b4ac349aa6df170e42d9e5dc88))


### 📚 Documentation

* **readme:** follow the common README layout ([#72](https://github.com/boreale-labs/boreale-link/issues/72)) ([6b9bad1](https://github.com/boreale-labs/boreale-link/commit/6b9bad1a9e381b37409b99ab6b141f56df63a63e))

## 0.2.0 (2026-12-01)

### Features

* **agent:** check the clock once a day by default ([#42](https://github.com/JigSawFr/boreale-link/pull/42))

## 0.1.0 (2026-11-30)

First release.

### Features

* **sync:** expose the weekly play budget to Home Assistant ([#40](https://github.com/JigSawFr/boreale-link/pull/40))
* **rules:** apply the weekly play budget in the agent ([#37](https://github.com/JigSawFr/boreale-link/pull/37))
* **sync:** expose the eye-care pauses to Home Assistant ([#38](https://github.com/JigSawFr/boreale-link/pull/38))
* **agent:** arm the eye-care pauses from rules.json breaks ([#36](https://github.com/JigSawFr/boreale-link/pull/36))
* **agent:** apply the play timer's local rules without the remote link ([#34](https://github.com/JigSawFr/boreale-link/pull/34))
* **agent:** publish the icon of any app in the foreground ([#28](https://github.com/JigSawFr/boreale-link/pull/28))
* **agent:** check the newest versions and the clocks ([#25](https://github.com/JigSawFr/boreale-link/pull/25))
* **agent:** this repository builds the agent and a release carries it ([#24](https://github.com/JigSawFr/boreale-link/pull/24))
* **relay:** the agent's control commands: info, leave the broker, come back ([#22](https://github.com/JigSawFr/boreale-link/pull/22))
* **agent:** the shared agent sysmodule and PlayGuard's module of it live here ([#21](https://github.com/JigSawFr/boreale-link/pull/21))
* **app:** a publish key in the registry file, which unlocks the homebrew's module in the agent ([#20](https://github.com/JigSawFr/boreale-link/pull/20))
* **relay:** the client of the agent's bl:link service, the wire structures and the buffers' codec ([#19](https://github.com/JigSawFr/boreale-link/pull/19))
* **relay:** the rules of the bl:link relay, which topics a module may publish and its queue of orders ([#18](https://github.com/JigSawFr/boreale-link/pull/18))
* **updates:** the newest release of each homebrew, checked once for all ([#10](https://github.com/JigSawFr/boreale-link/pull/10))
* **prefs:** the look the homebrews share ([#9](https://github.com/JigSawFr/boreale-link/pull/9))
* **cache:** the games' icons and names shared by the homebrews ([#8](https://github.com/JigSawFr/boreale-link/pull/8))
* **notices:** the shared bell's files, config/boreale/notices/, and a JSON reader ([#7](https://github.com/JigSawFr/boreale-link/pull/7))
* **app:** the registry of the Boréale homebrews installed, config/boreale/apps/ ([#6](https://github.com/JigSawFr/boreale-link/pull/6))
* **link-conf:** config/boreale/link.conf, the broker's settings every homebrew shares ([#5](https://github.com/JigSawFr/boreale-link/pull/5))
* **kv:** read the schema of a file and write back the keys a version does not know ([#3](https://github.com/JigSawFr/boreale-link/pull/3))
* **link:** the transport, the broker session and the flat files' reader, from PlayGuard ([#1](https://github.com/JigSawFr/boreale-link/pull/1))

### Bug Fixes

* **sync:** let the week date format show its width to the compiler ([#39](https://github.com/JigSawFr/boreale-link/pull/39))
* **sync:** publish the state again after the module was switched off ([#35](https://github.com/JigSawFr/boreale-link/pull/35))
* **agent:** read the console off the loop and time each service ([#29](https://github.com/JigSawFr/boreale-link/pull/29))

### Performance Improvements

* **sync:** do not republish an unchanged state or system document ([#30](https://github.com/JigSawFr/boreale-link/pull/30))

### Code Refactoring

* **sync:** stop reading the broker's keys from sync.conf ([#26](https://github.com/JigSawFr/boreale-link/pull/26))
* **agent:** the agent is boreale-link, and bl:link's Shutdown is its only stop ([#23](https://github.com/JigSawFr/boreale-link/pull/23))
