#!/usr/bin/env node
import { spawn } from 'child_process';
import { cpSync, existsSync, mkdirSync, rmSync } from 'fs';
import { join } from 'path';

const ROOT = process.cwd();
const DIST = join(ROOT, 'dist');

async function run(cmd, args) {
    return new Promise((resolve, reject) => {
        const proc = spawn(cmd, args, {
            stdio: 'inherit',
            shell: true,
            cwd: ROOT
        });
        
        proc.on('close', (code) => {
            if (code === 0) resolve();
            else reject(new Error(`Command failed with code ${code}`));
        });
    });
}

async function main() {
    console.log('🔨 Building jovian...\n');
    
    if (!existsSync(DIST)) {
        mkdirSync(DIST, { recursive: true });
    }
    
    console.log('📦 Step 1/3: Building native targets (elara + themisto)...');
    const vcpkgRoot = process.env.VCPKG_ROOT || '';
    const toolchainFile = vcpkgRoot ? `${vcpkgRoot}/scripts/buildsystems/vcpkg.cmake` : '';

    // Plain CMake now that there's no Node addon target needing cmake-js's
    // Node-ABI-aware configure step (CMAKE_JS_INC/LIB, forced /MT runtime).
    // JOVIAN_BUILD_ELARA/THEMISTO are independent options (both
    // default ON), so this single configure+build produces both targets.
    const configureArgs = ['-S', '.', '-B', 'dist/native'];
    if (toolchainFile) {
        configureArgs.push(`-DCMAKE_TOOLCHAIN_FILE="${toolchainFile}"`);
    }
    await run('cmake', configureArgs);
    await run('cmake', ['--build', 'dist/native', '--config', 'Release']);
    console.log('✅ Native targets built\n');
    
    console.log('📦 Step 2/3: Building TypeScript...');
    await run('npx', ['tsc', '--build']);
    console.log('✅ TypeScript compiled\n');

    console.log('📦 Step 3/3: Building the notebook page...');
    await run('npm', ['run', 'build:notebook']);
    // Beside themisto, as in the packages: `themisto --notebook` looks for it there
    const beside = join(DIST, 'native', 'Release', 'notebook');
    rmSync(beside, { recursive: true, force: true });
    cpSync(join(DIST, 'notebook'), beside, { recursive: true });
    console.log('✅ Notebook page built\n');
    
    console.log('🎉 Build complete!');
}

main().catch((err) => {
    console.error('❌ Build failed:', err.message);
    process.exit(1);
});
