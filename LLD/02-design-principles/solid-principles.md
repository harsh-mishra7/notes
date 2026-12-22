# SOLID Principles

Five guidelines for writing classes that are easy to change without breaking other things.

| | Principle | In one line | Warning sign |
|---|---|---|---|
| **S** | Single Responsibility | A class has one reason to change | You describe the class using "and" |
| **O** | Open/Closed | Add behaviour with new code, not by editing old code | An `if`/`switch` on type that keeps growing |
| **L** | Liskov Substitution | A subclass must work anywhere its parent does | An override that throws "not supported" |
| **I** | Interface Segregation | Many small interfaces beat one fat one | Empty methods written only to satisfy an interface |
| **D** | Dependency Inversion | Depend on interfaces, not concrete classes | Business logic creates its own database or API client |

The C++ snippets assume `using namespace std;` and the usual headers.

---

## S: Single Responsibility

> A class should have only one reason to change.

**Broken:** this class changes if the fee rules change, if the receipt layout changes, or if the storage changes.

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

**Fixed:** one job per class.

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

**Don't overdo it:** "one responsibility" doesn't mean "one method". Keep things together if they change for the same reason.

---

## O: Open/Closed

> Open for extension, closed for modification.

**Broken:** each new vehicle type means editing this tested function.

```cpp
enum class VehicleType { Bike, Car };

int hourlyRate(VehicleType type) {
    if (type == VehicleType::Bike) return 10;
    if (type == VehicleType::Car)  return 20;
    return 0;   // add Truck? edit here again
}
```

**Fixed:** a new type is a new class, and `totalFee` never changes.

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

**Don't overdo it:** a `switch` over a fixed set of values is fine. Add the abstraction where you expect change. The **Strategy** pattern is this principle in action.

---

## L: Liskov Substitution

> Code that works with the parent must keep working when given any subclass.

**Broken:** a bicycle has no number plate, so it breaks code that trusts `Vehicle`.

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

**Fixed:** the parent only promises what every child can do.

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

**The rule for overrides:** don't demand more than the parent did, don't deliver less, and don't throw unexpected errors.

**Classic example:** `Square` extending a `Rectangle` that has `setWidth` and `setHeight`. In maths a square is a rectangle, but setting a square's width also changes its height, which surprises code written for rectangles. "Is-a" in code is about **behaviour**, not real-world categories.

---

## I: Interface Segregation

> Don't force a class to depend on methods it doesn't use.

**Broken:** a cash-only machine has to fake two methods.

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

**Fixed:** small interfaces, and each class picks what it supports.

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

---

## D: Dependency Inversion

> High-level code shouldn't depend on low-level details. Both should depend on an abstraction.

**Broken:** the gate is tied to one provider. You can't switch it, or test the gate without calling the real one.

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

**Fixed:** the gate knows only the interface, and the concrete class is passed in.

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
