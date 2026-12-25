# Using Jovian from C++

Write a kernel for another language, or build your own program on the library that R, Python and Stata's kernels share.

```mermaid
flowchart TB
    adrastea["Adrastea<br>a library: messages, sockets, the kernel's loop"]
    adrastea --> elara["Elara: R"]
    adrastea --> carpo["Carpo: Python"]
    adrastea --> callisto["Callisto: Stata"]
    adrastea --> yours["Your language"]
    themisto["Themisto<br>starts and watches them"] -.-> elara
    themisto -.-> carpo
    themisto -.-> callisto
```

Adrastea does everything about Jupyter. You write only how your language runs code.

## Add it to your CMake project

```cmake
add_subdirectory(path/to/jovian/native adrastea-build)
target_link_libraries(your_target PRIVATE adrastea)
```

Its headers, definitions and libraries come along. This is the only way for now: there is no installed package for `find_package()`.

The public headers are in [`native/include/adrastea/`](../../native/include/adrastea).

## Write a kernel for another language

1. **Make a class** from [`adrastea::Interpreter`](../../native/include/adrastea/interpreter.hpp), and write its `*Impl()` methods: `configureImpl`, `executeRequestImpl`, `completeRequestImpl`, `kernelInfoRequestImpl` and so on.
2. **Register it** with `adrastea::registerInterpreter(this)`, before anything calls `getInterpreter()`.
3. **Write a `main()`** that reads the arguments into a `KernelConfiguration`, makes your interpreter, and runs `adrastea::Kernel::start()`.

Read Carpo first, it is the easiest: [`interpreter_py.cpp`](../../native/src/carpo/interpreter_py.cpp) for the class, `carpo.cpp` for `main()`. Python is loaded while it runs, not linked, so one build works with every version.

### What `executeRequestImpl` must do

- Call its reply callback exactly once.
- Read input with `adrastea::blockingInputRequest`. It throws when `allow_stdin` is off.
- After code that succeeded, work out `user_expressions` and return them in `createSuccessfulReply(payload, user_expressions)`.

`shutdownRequestImpl` must give `restart` back in `createShutdownReply(restart)`.

### Threads

Every method is called on the main thread, **with two exceptions**.

**`interruptRequestImpl()`** comes from another thread while your code runs. Tell the runtime to stop, return `createInterruptReply()`, and do nothing else there.

- Do it only while code is running. Keep an `std::atomic<bool>` for that. An interrupt that comes too late would stop the next cell.
- It must also wake calls that sleep. For R, set `R_interrupts_pending`, or `UserBreak` on Windows. For Python, send a real `SIGINT`: `PyErr_SetInterrupt()` doesn't wake `time.sleep()`.
- You may publish messages from there. Anything reached through `getInterpreter()` is not safe.

**`answersWhileBusyImpl(msg_type)`** lets you answer a request while code runs, such as `"complete_request"`. Return `true` only if that handler works on text alone, or takes your runtime's lock. The default is `false`.

Other control messages wait until the code has ended.

### Between cells

`idleImpl()` runs about every 20 ms while nothing is asked. Run your language's event loop there, so that timers go on. Elara runs `later::run_now()`, and Carpo one pass of asyncio.

## Build and test

You need [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` set, and R for its headers. [Building from source](building.md) has the details for each system.

```sh
cmake -S . -B dist/native -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build dist/native --config Release
```

For the tests, use a folder of its own:

```sh
cmake -S . -B dist/native-test -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DJOVIAN_BUILD_TESTS=ON
cmake --build dist/native-test --config Release
ctest --test-dir dist/native-test -C Release --output-on-failure --timeout 180
```

`CarpoTest` needs a Python, and skips itself without one. [Development](development.md) says what each test covers.
