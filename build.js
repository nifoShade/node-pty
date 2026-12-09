/**
 * Build script for node-pty with Android support
 */

const { execSync } = require('child_process');
const fs = require('fs');
const path = require('path');

function run(cmd, options = {}) {
  console.log(`$ ${cmd}`);
  try {
    execSync(cmd, { stdio: 'inherit', ...options });
    return true;
  } catch (error) {
    console.error(`Command failed: ${cmd}`);
    return false;
  }
}

function main() {
  const targetArch = process.env.npm_config_arch || process.arch;
  const targetPlatform = process.env.npm_config_platform || process.platform;
  const targetLibc = process.env.npm_config_libc || 'glibc';
  
  console.log(`Building for ${targetPlatform}-${targetArch} (${targetLibc})`);
  
  // Check for Android build
  const isAndroid = targetPlatform === 'android' || process.env.ANDROID_NDK_HOME;
  
  if (isAndroid) {
    console.log('Android build detected');
    
    if (!process.env.ANDROID_NDK_HOME) {
      console.error('ANDROID_NDK_HOME not set. Please set up Android NDK.');
      process.exit(1);
    }
    
    // Android build uses NDK toolchain
    const ndkHome = process.env.ANDROID_NDK_HOME;
    const apiLevel = process.env.ANDROID_API_LEVEL || '24';
    
    process.env.CC = path.join(ndkHome, 'toolchains', 'llvm', 'prebuilt', 'linux-x86_64', 'bin', `aarch64-linux-android${apiLevel}-clang`);
    process.env.CXX = path.join(ndkHome, 'toolchains', 'llvm', 'prebuilt', 'linux-x86_64', 'bin', `aarch64-linux-android${apiLevel}-clang++`);
    process.env.AR = path.join(ndkHome, 'toolchains', 'llvm', 'prebuilt', 'linux-x86_64', 'bin', 'llvm-ar');
    process.env.STRIP = path.join(ndkHome, 'toolchains', 'llvm', 'prebuilt', 'linux-x86_64', 'bin', 'llvm-strip');
    
    console.log(`Using NDK: ${ndkHome}`);
    console.log(`API Level: ${apiLevel}`);
    console.log(`CC: ${process.env.CC}`);
  }
  
  // Run node-gyp
  let gypArgs;
  
  if (isAndroid) {
    // For Android, only pass Android-specific args. There is no libc choice on
    // Android (bionic), so no --target_libc here.
    gypArgs = [
      'rebuild',
      '--target_arch=arm64',
      '--target_platform=android',
    ];
  } else {
    // For non-Android, use the platform args
    gypArgs = [
      'rebuild',
      `--target_arch=${targetArch}`,
      `--target_platform=${targetPlatform}`,
      `--target_libc=${targetLibc}`,
    ];
  }
  
  // Resolve node-gyp from this package first; a bare `node-gyp` is not on
  // PATH in every CI shell.
  const localGyp = path.join(__dirname, 'node_modules', 'node-gyp', 'bin', 'node-gyp.js');
  const gypCmd = fs.existsSync(localGyp)
    ? `"${process.execPath}" "${localGyp}"`
    : 'node-gyp';

  const success = run(`${gypCmd} ${gypArgs.join(' ')}`);
  
  if (!success) {
    process.exit(1);
  }
  
  // Copy binary to platform-specific name for easier loading
  const buildDir = path.join(__dirname, 'build', 'Release');
  const binaryName = isAndroid ? `pty-android-${targetArch}.node` : 'pty.node';
  const srcPath = path.join(buildDir, 'pty.node');
  const destPath = path.join(buildDir, binaryName);
  
  if (fs.existsSync(srcPath)) {
    fs.copyFileSync(srcPath, destPath);
    console.log(`Copied ${srcPath} -> ${destPath}`);
  }
  
  console.log('Build completed successfully!');
}

main();
