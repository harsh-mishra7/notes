# Singleton Pattern

## One-line definition

A class that can have **only one object**, which any code can reach.

**Everyday example:** a building has one main reception desk. Whoever you ask, they send you to the same one.

## The problem

Many parts of a program write to a log. If each part creates its own logger, the messages are split between them, and there is no single list or count:

```cpp
Logger a;
Logger b;   // a different object with its own messages
```

## The solution

Three steps:
1. Make the constructor **private**, so nobody else can create one.
2. **Delete copying**, so nobody can make a second one from the first.
3. Give access through one **static** method.

```cpp
#include <iostream>
#include <string>
using namespace std;

class Logger {
    int count = 0;

    Logger() = default;   // 1. private: no one else can create it

public:
    Logger(const Logger&) = delete;              // 2. no copies
    Logger& operator=(const Logger&) = delete;

    static Logger& instance() {                  // 3. the only way in
        static Logger logger;   // created once, on the first call
        return logger;
    }

    void log(const string& message) {
        count++;
        cout << count << ": " << message << endl;
    }
};

int main() {
    Logger::instance().log("car parked");
    Logger::instance().log("car left");   // same object, so the count goes on

    // Logger another;                     // does not compile: private constructor
    // Logger copy = Logger::instance();   // does not compile: copying is deleted
}
```

Output:

```text
1: car parked
2: car left
```

**The key line is `static Logger logger;`.** A `static` variable inside a function is created the first time that line runs, and is then kept until the program ends. This version is called the **Meyers singleton**.

**Is it thread-safe?** Since C++11, *creating* the object is: two threads can't create two of them. *Using* it isn't automatically safe. If several threads call `log()`, you need a `mutex` around the body.

## Why it is often criticised

A singleton is close to a **global variable**, and has the same problems:

- **Hidden dependencies:** `park()` looks like it needs nothing, but uses the logger inside.
- **Hard to test:** you can't easily swap in a fake logger, and the count carries over from one test to the next.
- **It breaks D:** the code depends on one concrete class.

## The usual better choice

Create **one object in `main()`** and pass it to whatever needs it:

```cpp
int main() {
    ConsoleLogger logger;       // only one, because we only make one
    ParkingLot lot(logger);     // the dependency is visible
}
```

This is dependency injection, the same idea as passing `PaymentMethod&` to `leave()`. A test can pass in a fake logger.

## When to use it, and when not to

**It can fit** when a second object would really be wrong and it is needed almost everywhere, such as a logger or the program's configuration.

**Don't use it** just because it is easy to reach from anywhere, or because you happen to need only one today. In interviews, people often make `ParkingLot` a singleton. If you do, be ready to say why, and mention the drawbacks.

## Common mistakes

- **Forgetting to delete the copy constructor.** `Logger copy = Logger::instance();` then makes a second object.
- **Returning by value** instead of by reference (`Logger&`).
- **The old `if (ptr == nullptr) ptr = new Logger();` version.** Without a lock, two threads can both create one.

## In JavaScript

A Node module is usually loaded once and then reused. So `module.exports = new Logger()` normally gives every file the same object.

## Self-test

- Why is the constructor private? → **so that only the class can create the object.**
- When is the object created? → **on the first call to `instance()`.**
- What is the usual alternative? → **create one object in `main()` and pass it in.**

## Interview one-liner

> Singleton makes sure a class has only one instance with a global access point. It is simple, but it hides dependencies and makes testing harder, so I'd usually prefer dependency injection.
