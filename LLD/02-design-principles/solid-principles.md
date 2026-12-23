# SOLID Principles

Five guidelines for writing classes that are easy to change without breaking other things.

Most of the cost of software comes after the first version: requirements change, new types get added, a library gets replaced. Code that works today can still be badly designed if every such change forces you to edit many classes and retest everything. Each SOLID principle targets one specific way that a change spreads further than it should.

They are guidelines, not laws. Each section below shows the idea, a broken example, the fix, what you gain, and where to stop.


The C++ snippets assume `using namespace std;` and the usual headers.

---

## S: Single Responsibility

> A class should have only one reason to change.

**What it means:** a "reason to change" is a person or group who can ask for a change. Pricing rules come from the business team, the receipt layout from whoever designs the customer-facing output, and the storage format from whoever runs the database. If one class serves all three, a request from any of them means opening the same class, and an edit made for one can break the other two by accident.

A quick test: describe the class in one sentence. If you need the word "and" ("it calculates the fee *and* prints the receipt *and* saves to the database"), it has more than one responsibility.

**Broken:** this class changes if the fee rules change, if the receipt layout changes, or if the storage changes. Three unrelated kinds of change all land in one file.

```cpp
class Ticket {
    int hours;

public:
    explicit Ticket(int hours) : hours(hours) {}
    int fee() const { return hours * 20; }
    void printReceipt() const { cout << "Fee: " << fee() << "\n"; }
    void saveToDatabase() const { /* SQL here */ }
};
```

**Fixed:** one job per class. `Ticket` only holds the data. The fee rule, the receipt layout and the storage each get their own class, so each kind of change has exactly one place to go.

```cpp
class Ticket {
    int hours;

public:
    explicit Ticket(int hours) : hours(hours) {}
    int getHours() const { return hours; }
};

class FeeCalculator {
public:
    int fee(const Ticket& t) const { return t.getHours() * 20; }
};

class ReceiptPrinter {
public:
    void print(int fee) const { cout << "Fee: " << fee << "\n"; }
};

class TicketRepository {
public:
    void save(const Ticket& t) { /* SQL here */ }
};
```

**Benefits:**
- **Safer changes:** editing the receipt layout can't break the fee calculation, because they're in different classes.
- **Easier testing:** you can test `FeeCalculator` without a database or a printer.
- **Easier to find things:** a wrong fee means you look in `FeeCalculator`.
- **Reuse:** `ReceiptPrinter` can be used elsewhere without dragging in the SQL code.
- **Fewer merge conflicts:** people working on fees and on storage edit different files.

**Don't overdo it:** "one responsibility" doesn't mean "one method". Keep things together if they change for the same reason. A `FeeCalculator` with methods for the hourly fee, the weekend surcharge and the daily cap is still one responsibility, because all three change when the pricing policy changes. Splitting it further only scatters one idea across several files.

---

## O: Open/Closed

> Open for extension, closed for modification.

**What it means:** you should be able to add new behaviour (open for extension) without editing code that already works and is already tested (closed for modification). Every edit to working code is a chance to break it, and it forces you to retest everything that code touches. If a new feature can arrive as a *new* class, the old code is never at risk.

The way to get there is to find the part that varies (here, the rate per vehicle type), put it behind an abstraction, and let the rest of the code talk only to that abstraction.

**Broken:** each new vehicle type means editing this tested function. In a real codebase the same `if` chain usually appears in several places (rate, spot size, receipt text), so adding one type means finding and editing all of them, and missing one is a silent bug.

```cpp
enum class VehicleType { Bike, Car };

int hourlyRate(VehicleType type) {
    if (type == VehicleType::Bike) return 10;
    if (type == VehicleType::Car)  return 20;
    return 0;   // add Truck? edit here again
}
```

**Fixed:** a new type is a new class, and `totalFee` never changes. Each vehicle carries its own rate, so `totalFee` doesn't need to know which types exist. It just asks whatever vehicle it was given.

```cpp
class Vehicle {
public:
    virtual ~Vehicle() = default;
    virtual int hourlyRate() const = 0;
};

class Bike : public Vehicle {
public:
    int hourlyRate() const override { return 10; }
};

class Car : public Vehicle {
public:
    int hourlyRate() const override { return 20; }
};

class Truck : public Vehicle {   // new: nothing above was edited
public:
    int hourlyRate() const override { return 40; }
};

int totalFee(const Vehicle& v, int hours) { return v.hourlyRate() * hours; }
```

**Benefits:**
- **Less risk of breaking old features:** adding `Truck` doesn't touch the tested `Bike` and `Car` code.
- **Faster to add features:** you write one new class, and don't hunt for every `if` that checks the type.
- **Fewer forgotten cases:** the compiler won't let you create a `Truck` without `hourlyRate()`. The `if` version silently returned 0.
- **Smaller tests and reviews:** you mainly test and review the new class.

**Don't overdo it:** a `switch` over a fixed set of values (days of the week, card suits) is fine, because that set will never grow. No code is closed against every possible change, so you choose which kind of change to make cheap. Add the abstraction where you expect change, or the second time you find yourself editing the same `if` chain. The **Strategy** pattern is this principle in action.

---

## L: Liskov Substitution

> Code that works with the parent must keep working when given any subclass.

**What it means:** a parent class is a promise to its callers: "anything of this type can do these things." A function that takes a `Vehicle&` is written against that promise and has no idea which subclass it will actually receive. Inheritance is only safe if every subclass keeps the promise. A subclass that compiles fine but throws, does nothing, or returns something the caller didn't expect has broken it.

This is the principle that decides whether inheritance is the right tool at all. If the child can't do everything the parent promises, it shouldn't be a child of that parent.

**Broken:** a bicycle has no number plate, so it breaks code that trusts `Vehicle`. The code compiles, and `logEntry` looks correct when you read it. The failure only appears at runtime, on the day someone passes in a `Bicycle`.

```cpp
class Vehicle {
public:
    virtual ~Vehicle() = default;
    virtual string plate() const { return "KA-01-1234"; }
};

class Bicycle : public Vehicle {
public:
    string plate() const override { throw logic_error("no plate"); }
};

void logEntry(const Vehicle& v) { cout << v.plate() << "\n"; }   // fails for Bicycle
```

**Fixed:** the parent only promises what every child can do. `plate()` moves down into `MotorVehicle`, a narrower type that only vehicles with a plate inherit from. Code that needs a plate asks for a `MotorVehicle`.

```cpp
class Vehicle {
public:
    virtual ~Vehicle() = default;
    virtual int spotsNeeded() const = 0;
};

class MotorVehicle : public Vehicle {
public:
    virtual string plate() const = 0;
};

class Car : public MotorVehicle {
public:
    int spotsNeeded() const override { return 1; }
    string plate() const override { return "KA-01-1234"; }
};

class Bicycle : public Vehicle {
public:
    int spotsNeeded() const override { return 1; }
};

void logEntry(const MotorVehicle& v) { cout << v.plate() << "\n"; }   // can't be given a Bicycle
```

The mistake is now a compile error, not a crash at runtime.

**Benefits:**
- **Polymorphism you can trust:** a function that takes a `Vehicle&` works for every vehicle, including ones written later.
- **Fewer runtime surprises:** no unexpected exceptions from a subclass the caller didn't know about.
- **No type checks in the caller:** you don't need `if (it's a Bicycle)` before each call.
- **Reusable tests:** tests written for the parent's behaviour can be run against every subclass.

**The rule for overrides:**
- **Don't demand more than the parent did.** If the parent accepts any amount, the child can't reject amounts above 1000.
- **Don't deliver less.** If the parent promises to return a valid plate, the child can't return an empty string.
- **Don't throw unexpected errors.** The caller only prepared for the errors the parent documents.

**Classic example:** `Square` extending a `Rectangle` that has `setWidth` and `setHeight`. In maths a square is a rectangle, but setting a square's width also changes its height, which surprises code written for rectangles. "Is-a" in code is about **behaviour**, not real-world categories.

---

## I: Interface Segregation

> Don't force a class to depend on methods it doesn't use.

**What it means:** an interface should be shaped by what its users need, not by everything a "full" implementation could do. A fat interface hurts in two directions. Classes that implement it must write methods they can't really support. Code that uses it sees methods it never calls, and still has to be recompiled and rechecked when those methods change.

Split a large interface along the lines of who uses what. Each resulting interface describes one capability, and a class takes on only the capabilities it really has.

**Broken:** a cash-only machine has to fake two methods. The empty `swipeCard()` is worse than a missing one: a caller can call it, get no error, and believe the customer has paid.

```cpp
class PaymentMachine {
public:
    virtual ~PaymentMachine() = default;
    virtual void takeCash(int amount) = 0;
    virtual void swipeCard(int amount) = 0;
    virtual void scanUpi(int amount) = 0;
};

class CashBox : public PaymentMachine {
public:
    void takeCash(int amount) override { /* works */ }
    void swipeCard(int amount) override { /* can't do this */ }
    void scanUpi(int amount) override { /* can't do this */ }
};
```

**Fixed:** small interfaces, and each class picks what it supports. A function that needs card payment takes a `CardAcceptor&`, so it can only ever be handed a machine that really accepts cards. (A `UpiAcceptor` would follow the same shape.)

```cpp
class CashAcceptor {
public:
    virtual ~CashAcceptor() = default;
    virtual void takeCash(int amount) = 0;
};

class CardAcceptor {
public:
    virtual ~CardAcceptor() = default;
    virtual void swipeCard(int amount) = 0;
};

class CashBox : public CashAcceptor {
public:
    void takeCash(int amount) override { /* works */ }
};

class Kiosk : public CashAcceptor, public CardAcceptor {
public:
    void takeCash(int amount) override { /* works */ }
    void swipeCard(int amount) override { /* works */ }
};
```

**Benefits:**
- **No fake methods:** `CashBox` has no empty `swipeCard()` that looks like it works but does nothing.
- **Mistakes caught early:** passing a `CashBox` where a `CardAcceptor` is needed is a compile error.
- **Changes stay contained:** changing `CardAcceptor` doesn't affect `CashBox`.
- **Clearer code:** the interfaces a class inherits from tell you exactly what it can do.
- **Simpler test fakes:** you implement one or two methods, not ten.

In C++, a class can inherit from several pure virtual classes, just as a Java class can implement several interfaces.

**Don't overdo it:** one interface per method is the opposite mistake. Methods that are always used together (`open()` and `close()`) belong in the same interface. Split when you see a real implementer that can't support part of it, or a real caller that only needs part of it.

---

## D: Dependency Inversion

> High-level code shouldn't depend on low-level details. Both should depend on an abstraction.

**What it means:** high-level code is the business rule ("when a car exits, charge the fee"). Low-level code is the detail that carries it out (the Razorpay SDK, a MySQL driver, the file system). Details change far more often than rules: providers get replaced, APIs get new versions. If the rule depends directly on a detail, every change to the detail reaches into the business logic.

**Why "inversion":** in the naive design the arrow points from the rule down to the detail (`ExitGate` → `RazorpayClient`). After the fix, the gate depends on an interface that describes what *it* needs, and the Razorpay class depends on that same interface by implementing it. The detail now points up at the abstraction, which is the reverse of where it started.

**Broken:** the gate is tied to one provider. You can't switch it, or test the gate without calling the real one. Two separate problems are packed into one line: the gate names a concrete class, and it also creates that object itself, so nobody outside can supply a different one.

```cpp
class RazorpayClient {
public:
    void charge(int amount) { /* network call */ }
};

class ExitGate {
    RazorpayClient client;   // concrete class, created here

public:
    void checkout(int amount) { client.charge(amount); }
};
```

**Fixed:** the gate knows only the interface, and the concrete class is passed in. Whoever builds the gate (usually `main` or a setup function) decides which processor it gets: the real one in production, the fake one in tests.

```cpp
class PaymentProcessor {
public:
    virtual ~PaymentProcessor() = default;
    virtual void charge(int amount) = 0;
};

class RazorpayProcessor : public PaymentProcessor {
public:
    void charge(int amount) override { /* network call */ }
};

class FakeProcessor : public PaymentProcessor {   // for tests
public:
    int charged = 0;
    void charge(int amount) override { charged += amount; }
};

class ExitGate {
    PaymentProcessor& processor;   // not owned

public:
    explicit ExitGate(PaymentProcessor& p) : processor(p) {}
    void checkout(int amount) { processor.charge(amount); }
};
```

**Benefits:**
- **Easy to swap:** moving from Razorpay to another provider means writing one new class. `ExitGate` stays the same.
- **Easy to test:** pass in `FakeProcessor`, and no real payment or network call happens.
- **Business logic is protected:** a change in the provider's API stays inside `RazorpayProcessor`.
- **Parallel work:** once the interface is agreed, one person can build the gate while another builds the processor.

**Don't mix these up:**
- **Dependency Inversion** is the principle: depend on abstractions.
- **Dependency Injection** is a technique for it: pass the dependency in, usually through the constructor.

You can have one without the other. Passing a concrete `RazorpayClient` into the constructor is injection without inversion: the gate still depends on a concrete class.

**Don't overdo it:** you don't need an interface in front of stable things like `std::string` or `std::vector`. Invert the dependencies that are likely to be replaced or that make testing hard: payment providers, databases, network calls, the clock.

---

## Benefits at a glance

| | Main benefit | Without it |
|---|---|---|
| **S** | A change stays in one place | Fixing one feature breaks an unrelated one |
| **O** | New features don't risk old ones | Every new type means editing tested code |
| **L** | Any subclass can be used safely | Crashes and type checks at runtime |
| **I** | Classes carry only what they need | Fake methods and needless changes |
| **D** | Parts can be swapped and tested alone | Business logic is stuck to one tool |

**The cost:** you get more classes and files, and more jumping between them. It pays off where code changes often.

---

## How they connect

- **D makes O possible:** if you depend on an interface, you can add implementations without editing the code that uses them.
- **L keeps O safe:** new subclasses only plug in cleanly if they behave like the parent promised.
- **I is close to S:** I keeps interfaces focused, and S keeps classes focused.

## Easy to confuse

| Pair | Difference |
|---|---|
| S vs I | S is about what a class **does**. I is about what an interface **forces on others**. |
| L vs I | Both can show up as "not supported" methods. L is broken when a subclass **breaks the parent's promise**. I is broken when the interface **asked for too much**. |
| O vs D | O is the **goal** (extend without editing). D is a common **way** to get there. |

## When not to apply them

SOLID helps code that changes. Giving every class an interface "just in case" makes simple code harder to read. In an interview, use an interface where you expect variation (pricing, payment, spot allocation) and say why.

## Self-test

- `UserService` validates input, sends emails and writes logs → breaks **S**.
- Adding PayPal means editing a `switch` in `checkout()` → breaks **O**.
- `Penguin` extends `Bird` and throws in `fly()` → breaks **L**.
- `Robot` implements `Worker` and leaves `eat()` empty → breaks **I**.
- `OrderService` creates its own `MySQLDatabase` → breaks **D**.

## Interview one-liner

> SOLID keeps change cheap: give each class one job, extend with new classes and not edits, make subclasses honour the parent's promises, keep interfaces small, and depend on abstractions.
