/**
 * node-pty with Android ARM64 support
 * 
 * This package provides pseudo-terminal support for Node.js
 * with Android ARM64 compatibility.
 */

const path = require('path');
const fs = require('fs');

// Platform-specific binary names
const PLATFORM = process.platform;
const ARCH = process.arch;

function getBinaryName() {
  if (PLATFORM === 'android') {
    return `pty-android-${ARCH}.node`;
  }
  
  const platformMap = {
    'darwin': 'darwin',
    'linux': 'linux',
    'win32': 'win32'
  };
  
  const archMap = {
    'x64': 'x64',
    'arm64': 'arm64',
    'ia32': 'x86'
  };
  
  const platform = platformMap[PLATFORM] || PLATFORM;
  const arch = archMap[ARCH] || ARCH;
  
  return `pty-${platform}-${arch}.node`;
}

function loadBinary() {
  const binaryName = getBinaryName();
  const binaryPath = path.join(__dirname, 'build', 'Release', binaryName);
  
  // Try local build first
  if (fs.existsSync(binaryPath)) {
    return require(binaryPath);
  }
  
  // Try prebuilds
  const prebuildPath = path.join(__dirname, 'prebuilds', `${PLATFORM}-${ARCH}`, binaryName);
  if (fs.existsSync(prebuildPath)) {
    return require(prebuildPath);
  }
  
  // Try standard build location
  const standardPath = path.join(__dirname, 'build', 'Release', 'pty.node');
  if (fs.existsSync(standardPath)) {
    return require(standardPath);
  }
  
  throw new Error(
    `Could not find node-pty binary for ${PLATFORM}-${ARCH}. ` +
    `Tried: ${binaryPath}, ${prebuildPath}, ${standardPath}`
  );
}

let native;
try {
  native = loadBinary();
} catch (error) {
  // Provide helpful error message
  const optionalDependencies = require('./package.json').optionalDependencies || {};
  const packageName = `@nifoshade/node-pty-${PLATFORM}-${ARCH}`;
  
  if (packageName in optionalDependencies) {
    throw new Error(
      `The @nifoshade/node-pty package supports your platform (${PLATFORM}-${ARCH}), ` +
      `but it could not find the platform-specific binary: ${packageName}\n\n` +
      `This can happen if you use the "--omit=optional" (or "--no-optional") npm flag. ` +
      `Remove that flag to use @nifoshade/node-pty.\n\n` +
      `Original error: ${error.message}`
    );
  } else {
    throw new Error(
      `The @nifoshade/node-pty package currently does not support your platform: ${PLATFORM}-${ARCH}\n\n` +
      `Original error: ${error.message}`
    );
  }
}

// Export the native module
module.exports = native;

// Also support named exports for TypeScript compatibility
module.exports.createTerminal = native.createTerminal || native.fork;
module.exports.fork = native.fork;
module.exports.open = native.open;
module.exports.spawn = native.spawn;
