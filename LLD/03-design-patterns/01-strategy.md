# Strategy Pattern

## One-line definition

Put each way of doing a job in its own class, so you can **swap one for another** without changing the code that uses it.

**Everyday example:** a maps app can take you to the same place by car, by bus or on foot. The goal is the same and only the method changes. Each method is a strategy.

## The problem

The parking fee depends on the day. The first idea is an `if` chain:

```cpp
int fee(string day, int hours, int rate) {
    if (day == "WEEKDAY") return hours * rate;
    if (day == "WEEKEND") return 2 * hours * rate;
    if (day == "HOLIDAY") return (hours - 1) * rate;
    return 0;   // new pricing rule? edit here again
}
```

This is fine while the rules are few and short. It starts to hurt when:
- new rules keep coming, and each one means editing code that already works
- the rules get longer, and they all sit in one function
- you want to test one rule without the others

## The solution

Three parts:

| Part | Job | In the parking lot |
|---|---|---|
| **Strategy** | the interface: *what* must be done | `PricingStrategy` |
| **Concrete strategies** | the different *ways* to do it | `WeekdayPricing`, `WeekendPricing` |
| **Context** | uses a strategy without knowing which one | `ParkingLot` |

```mermaid
classDiagram
    class PricingStrategy {
        <<interface>>
        +fee(hours, rate) int
    }
    ParkingLot --> PricingStrategy : uses
    PricingStrategy <|.. WeekdayPricing
    PricingStrategy <|.. WeekendPricing
```

```cpp
#include <iostream>
#include <memory>
using namespace std;

// Strategy
class PricingStrategy {
public:
    virtual ~PricingStrategy() = default;
    virtual int fee(int hours, int rate) = 0;
};

// Concrete strategies
class WeekdayPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override { return hours * rate; }
};

class WeekendPricing : public PricingStrategy {
public:
    int fee(int hours, int rate) override { return 2 * hours * rate; }
};

// Context
class ParkingLot {
    unique_ptr<PricingStrategy> pricing;

public:
    explicit ParkingLot(unique_ptr<PricingStrategy> p) : pricing(move(p)) {}

    void setPricing(unique_ptr<PricingStrategy> p) { pricing = move(p); }

    void leave(int hours) {
        cout << "FEE " << pricing->fee(hours, 20) << endl;   // no if, no day
    }
};

int main() {
    ParkingLot lot(make_unique<WeekdayPricing>());
    lot.leave(3);

    lot.setPricing(make_unique<WeekendPricing>());   // swap it while running
    lot.leave(3);
}
```

Output:

```text
FEE 60
FEE 120
```

The key line is `pricing->fee(hours, 20)`. `ParkingLot` doesn't know which rule it is using.

## Where it is in my parking lot

It is used twice in [parkinglot.cpp](../Code/parking-lot/parkinglot.cpp):

- **Pricing:** `leave()` picks a strategy by name: `pricing[day]->fee(hours, area.rate)`.
- **Payment:** `leave()` is given one as a parameter: `payment.pay(fee)`.

So a context can get its strategy in different ways: through the constructor, a setter, a method parameter, or a lookup in a map.

## Benefits

- **Easy to add:** night pricing was one new class and one new line in the map.
- **Easy to test:** each rule can be tested alone.
- **Swappable:** the behaviour can change while the program runs.

It uses **O** (new rules are new classes) and **D** (the context depends on the interface).

## When to use it, and when not to

**Use it** when there are several ways to do the same job, and you expect more or need to choose one while the program runs.

**Don't use it** when there is only one way, or two short ones that never change. A plain `if` is simpler (KISS, YAGNI).

## Common mistakes

- **Checking the type inside the context.** `if (it is weekend pricing)` in `ParkingLot` brings the `if` chain back.
- **Forgetting the virtual destructor** on the interface.
- **Expecting every `if` to disappear.** Something still has to choose the strategy. The pattern moves that choice to one place.

## Strategy vs State

The class diagrams look the same. With Strategy, **the caller chooses** the behaviour. With [State](04-state.md), **the object changes its own** behaviour as things happen to it.

## Self-test

- Which part is `ParkingLot`? → **the context.**
- What changes in `ParkingLot::leave()` when a new pricing rule is added? → **nothing.**
- Are the payment classes a Strategy too? → **yes, they are different ways to pay.**

## Interview one-liner

> Strategy puts interchangeable algorithms behind one interface, so the code that uses them can switch between them without changing.
