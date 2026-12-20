# lamejs (vendored)

`lame.min.js` is the built file of [lamejs](https://github.com/zhuker/lamejs) 1.2.1, a JavaScript
port of the [LAME](https://lame.sourceforge.io/) MP3 encoder, copied unmodified from the npm package
`lamejs@1.2.1` (sha256 `15d285e2587b3bdbfd18a68de6ce07cc074f7480a82c3815da2dc1c348ec6df4`).

It is licensed under the GNU Lesser General Public License version 3 (`COPYING.LGPL-3.0`, which
supplements `COPYING.GPL-3.0`); `LICENSE` is the note that comes with the package. Its source code is at
https://github.com/zhuker/lamejs.

The web transcoder loads it only when someone downloads a decoded file as MP3, in a worker of its own
(`../../encode/mp3-worker.js`), and does not modify it; it can be replaced by any compatible build of
lamejs.
