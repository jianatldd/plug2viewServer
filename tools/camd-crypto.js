'use strict';

const tag = 'mbedtls-3.6.8';
const revision = '82e69999f91126589a28b70dd75b69fbcabe2711';
const source = '.build/webrtc/' + tag;
const flags = ['-Icamera/src', '-I' + source + '/include', '-DMBEDTLS_CONFIG_FILE="camd-mbedtls.h"', '-pthread'];
const archive = '.build/webrtc/libcamd-net.a';
module.exports = {tag, revision, source, flags, archive};
