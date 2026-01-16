# Root Library - Best Practices & Counter Patterns

## Table of Contents
1. [Pipe Operator Memory Limits](#pipe-operator-memory-limits)
2. [Counter Patterns](#counter-patterns)
3. [Memory Management](#memory-management)
4. [Signal Capture Size](#signal-capture-size)
5. [Performance Considerations](#performance-considerations)
6. [Common Pitfalls](#common-pitfalls)

---

## Pipe Operator Memory Limits

### Understanding the Constraint

**Critical**: The pipe operator (`|`) for signal transformations has **memory limits** that you must be aware of. Each pipe operation creates a new lambda closure that captures the previous signal, leading to nested captures.

### Why This Happens

When you chain pipe operations:

```cpp
auto result = from(engine, signal)
    | filter([](int x) { return x > 0; })
    | fmap([](int x) { return x * 2; })
    | arr([](int x) { return x + 1; });
```

Each `|` operation creates a lambda that **captures** the entire previous chain:

```cpp
// Internally, this creates nested lambdas:
filter_op(signal)           // Lambda 1: captures 'signal'
  -> fmap_op(lambda_1)      // Lambda 2: captures Lambda 1
    -> arr_op(lambda_2)     // Lambda 3: captures Lambda 2
```

### Memory Impact

Each nested lambda capture increases the **signal storage size**:

1. **First lambda**: Captures original signal (~8-16 bytes)
2. **Second lambda**: Captures first lambda (~16-32 bytes)
3. **Third lambda**: Captures second lambda (~32-48 bytes)
4. **And so on...**

### Default Limits

The `RootEngine` has a configurable `MAX_SIGNAL_BYTES` template parameter (default: **48 bytes**):

```cpp
// Default: 48 bytes max per signal
RootEngine<4096, 64, 48> engine;

// Custom: 96 bytes max per signal
RootEngine<4096, 64, 96> engine;
```

### Best Practices for Pipe Chains

#### ✅ **Good: Short Chains (2-3 operations)**

```cpp
// ✅ OK: 2-3 pipe operations (within 48-byte limit)
auto clean = from(engine, raw_signal)
    | filter([](float x) { return x > 0; })
    | fmap([](float x) { return x * 2.0f; });
```

#### ❌ **Bad: Long Chains (4+ operations)**

```cpp
// ❌ BAD: Too many pipe operations
auto result = from(engine, signal)
    | filter(...)    // Lambda 1
    | fmap(...)      // Lambda 2
    | arr(...)       // Lambda 3
    | filter(...)    // Lambda 4 - likely exceeds 48 bytes!
    | fmap(...);     // Lambda 5 - definitely too large
```

#### ✅ **Solution 1: Break Into Multiple Steps**

```cpp
// ✅ GOOD: Break long chains into steps
auto step1 = from(engine, raw_signal)
    | filter([](float x) { return x > 0; })
    | fmap([](float x) { return x * 2.0f; });

// Create behavior from intermediate step
auto step1_behavior = step1.hold(0.0f, sum);

// Use behavior as new signal source
auto step2 = from(engine, step1_behavior)
    | filter([](float x) { return x > 100; })
    | arr([](float x) { return (int)x; });
```

#### ✅ **Solution 2: Combine Operations**

```cpp
// ✅ GOOD: Combine operations into single lambda
auto combined = from(engine, raw_signal)
    | filter([](float x) { 
        // Do both filter and transform in one step
        return x > 0 ? x * 2.0f : 0.0f; 
    });
```

#### ✅ **Solution 3: Increase Signal Storage**

```cpp
// ✅ GOOD: Increase MAX_SIGNAL_BYTES if needed
RootEngine<4096, 64, 96> engine;  // 96 bytes instead of 48

auto long_chain = from(engine, signal)
    | filter(...)
    | fmap(...)
    | arr(...)
    | filter(...)
    | fmap(...);  // Now OK with 96 bytes
```

### Compile-Time Safety

The library uses `static_assert` to catch signal size issues at **compile time**:

```cpp
template<typename Beh, typename Sig>
void register_task(Beh* b, const Sig& s) {
    static_assert(sizeof(Sig) <= MAX_SIGNAL_BYTES, 
        "Signal capture too large. Increase MAX_SIGNAL_BYTES or shorten pipe chain.");
    // ...
}
```

**If your signal is too large**, you'll get a compile-time error:
```
error: static assertion failed: Signal capture too large
```

---

## Counter Patterns

### What Are Counter Patterns?

Counter patterns are techniques to **avoid exceeding memory limits** when working with pipe chains:

1. **Break long chains** into smaller steps with behaviors
2. **Use behaviors as intermediate storage** to reset signal size
3. **Combine operations** where possible
4. **Plan memory budget** upfront

### Pattern 1: Stepwise Composition

**Problem**: Long pipe chain exceeds memory limit

```cpp
// ❌ BAD: Too many nested lambdas
auto result = from(engine, signal)
    | op1(...)
    | op2(...)
    | op3(...)
    | op4(...)
    | op5(...);  // Exceeds MAX_SIGNAL_BYTES
```

**Solution**: Break into steps with behaviors

```cpp
// ✅ GOOD: Break into steps
// Step 1: Pipe operations → Behavior
auto step1_signal = from(engine, signal)
    | op1(...)
    | op2(...);
auto step1_behavior = step1_signal.hold(initial, reducer);

// Step 2: Behavior → Signal → Behavior
auto step2_signal = from(engine, step1_behavior)
    | op3(...)
    | op4(...);
auto step2_behavior = step2_signal.hold(initial, reducer);

// Step 3: Final transformation
auto final = from(engine, step2_behavior)
    | op5(...);
```

### Pattern 2: Behavior as Signal Source

**Use behaviors to "reset" signal size**:

```cpp
RootEngine<4096> engine;

// Create behavior (stored in engine, not in signal)
auto accumulator = from(engine, clock_signal).hold(0, sum);

// Use behavior as new signal source (small capture size)
auto transformed = from(engine, accumulator)
    | filter([](int x) { return x > 100; })
    | arr([](int x) { return x * 2; });

// Each new chain starts fresh with small capture size
```

### Pattern 3: Operation Fusion

**Combine multiple operations into single lambda**:

```cpp
// ❌ BAD: Multiple pipe operations
auto result = from(engine, signal)
    | filter([](int x) { return x > 0; })
    | fmap([](int x) { return x * 2; })
    | arr([](int x) { return x + 1; });

// ✅ GOOD: Fused operation
auto result = from(engine, signal)
    | arr([](int x) {
        if (x <= 0) return 0;
        return (x * 2) + 1;
    });
```

### Pattern 4: Memory Budget Planning

**Plan your memory budget upfront**:

```cpp
// Calculate approximate signal sizes:
// - Base signal: ~8 bytes
// - Each pipe op: +8-16 bytes (captures previous)
// - Total needed: base + (ops * 12) bytes

// Example: 5 operations
// Needed: 8 + (5 * 12) = 68 bytes
// Default: 48 bytes ❌
// Solution: Increase to 96 bytes ✅

RootEngine<4096, 64, 96> engine;  // 96 bytes max
```

---

## Memory Management

### Arena Allocation

Root uses **arena allocation** (fixed-size memory pool) for behaviors:

- ✅ **Zero heap allocations** during runtime
- ✅ **Deterministic memory usage**
- ✅ **Cache-friendly** (contiguous memory)
- ❌ **Fixed size** (configure at compile time)

### Configuring Engine Size

```cpp
// Template parameters:
// 1. MEMORY_POOL_SIZE: Total arena size (default: 4096 bytes)
// 2. MAX_TASKS: Maximum number of behaviors (default: 64)
// 3. MAX_SIGNAL_BYTES: Maximum signal capture size (default: 48 bytes)

// Small embedded system
RootEngine<2048, 32, 32> small_engine;

// Medium system
RootEngine<4096, 64, 48> medium_engine;  // Default

// Large system
RootEngine<8192, 128, 96> large_engine;
```

### Memory Pool Monitoring

```cpp
RootEngine<4096> engine;

// After building your network
auto stats = engine.get_diagnostics();
std::cout << "Pool used: " << stats.pool_used << " / " << stats.pool_total << std::endl;
std::cout << "Tasks: " << stats.tasks_active << " / " << stats.tasks_total << std::endl;

// Check for issues
if (stats.pool_used > stats.pool_total * 0.8) {
    // Warning: Pool usage > 80%
}
```

---

## Signal Capture Size

### What Gets Captured?

When you create a signal chain, each lambda captures:

1. **Captured variables** from your lambdas
2. **Previous lambda** in the chain
3. **Function pointers** to operators

### Estimating Capture Size

```cpp
// Simple signal: ~8-16 bytes
auto sig1 = constant(42);  // Captures: int (4 bytes) + lambda overhead

// Capturing signal: +size of captured variables
auto x = 10;
auto sig2 = [x](int t) { return x + t; };  // Captures: int (4 bytes)

// Multiple captures: Additive
auto a = 1;
auto b = 2.0f;
auto sig3 = [a, b](int t) { return a + b + t; };  // Captures: int + float (8 bytes)

// Pipe chain: Multiplicative (nested captures)
// Each pipe adds ~8-16 bytes
```

### Tools for Checking

Use `sizeof` at compile time to check:

```cpp
// Check signal size
auto signal = constant(42);
auto chain = from(engine, signal) | filter([](int x) { return x > 0; });
static_assert(sizeof(decltype(chain.signal)) <= 48, "Signal too large");
```

---

## Performance Considerations

### 1. Minimize Pipe Chains

**Shorter chains = faster evaluation**:

```cpp
// ✅ FAST: Short chain
auto fast = from(engine, signal)
    | filter(pred)
    | arr(fn);

// ❌ SLOW: Long chain (each pipe adds indirection)
auto slow = from(engine, signal)
    | filter(pred1)
    | filter(pred2)
    | filter(pred3)
    | arr(fn1)
    | arr(fn2);
```

### 2. Use Behaviors for Repeated Computation

**Behaviors cache results**, signals recompute:

```cpp
// ❌ SLOW: Recomputes on every call
auto signal = from(engine, raw) | filter(...) | fmap(...);
int val1 = signal(t);  // Computes
int val2 = signal(t);  // Computes again

// ✅ FAST: Behavior caches
auto behavior = from(engine, raw) | filter(...) | fmap(...);
auto cached = behavior.hold(0, last_val);
int val1 = cached(t);  // Computes
int val2 = cached(t);  // Returns cached value
```

### 3. Prefer Method Chaining for Behaviors

**Method chaining doesn't create nested lambdas**:

```cpp
// ✅ GOOD: Method chaining (no nested captures)
auto behavior = from(engine, signal).hold(0, sum);

// ❌ BAD: Would create nested captures (if pipe worked)
// auto behavior = from(engine, signal) | hold(0, sum);  // Not supported
```

---

## Common Pitfalls

### Pitfall 1: Excessive Pipe Chaining

```cpp
// ❌ PROBLEM: Too many pipe operations
auto result = from(engine, signal)
    | filter(...)
    | fmap(...)
    | arr(...)
    | filter(...)
    | fmap(...)
    | arr(...);  // Compile error: Signal capture too large

// ✅ SOLUTION: Break into steps or increase MAX_SIGNAL_BYTES
```

### Pitfall 2: Large Captures in Lambdas

```cpp
// ❌ PROBLEM: Capturing large objects
struct BigStruct { int data[100]; };
BigStruct big;
auto signal = [big](int t) { return big.data[0] + t; };  // Captures 400 bytes!

// ✅ SOLUTION: Capture by reference (if stable) or use pointers
auto signal = [&big](int t) { return big.data[0] + t; };  // Captures 8 bytes (pointer)
```

### Pitfall 3: Forgetting to Configure Engine

```cpp
// ❌ PROBLEM: Using default (48 bytes) for large chains
RootEngine<> engine;  // Default: 48 bytes
auto large_chain = from(engine, signal) | ... | ... | ...;  // Fails

// ✅ SOLUTION: Increase MAX_SIGNAL_BYTES
RootEngine<4096, 64, 96> engine;  // 96 bytes
```

### Pitfall 4: Mixing Signal and Behavior Syntax

```cpp
// ❌ PROBLEM: Trying to pipe behavior operators
auto result = from(engine, signal) | hold(0, sum);  // Compile error!

// ✅ SOLUTION: Use method chaining for behaviors
auto result = from(engine, signal).hold(0, sum);
```

---

## Summary

### Key Takeaways

1. **Pipe chains have memory limits** - Default: 48 bytes per signal
2. **Each pipe operation adds ~8-16 bytes** of capture overhead
3. **Break long chains** into steps with behaviors
4. **Use behaviors to reset** signal capture size
5. **Configure engine size** based on your needs
6. **Check compile-time errors** - They catch size issues early

### Quick Reference

| Operation | Memory Impact | Recommendation |
|-----------|---------------|----------------|
| 1-2 pipe ops | ~16-32 bytes | ✅ Safe |
| 3 pipe ops | ~32-48 bytes | ⚠️ At limit |
| 4+ pipe ops | >48 bytes | ❌ Break into steps |
| Behavior | Stored in pool | ✅ Use to reset chains |

### Recommended Limits

- **Short chains**: 2-3 pipe operations (default 48 bytes OK)
- **Medium chains**: 4-5 pipe operations (increase to 96 bytes)
- **Long chains**: 6+ pipe operations (break into steps)

Remember: **When in doubt, break it up into behaviors!**
