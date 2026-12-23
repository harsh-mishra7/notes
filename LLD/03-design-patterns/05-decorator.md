# Decorator Pattern

## One-line definition

Add extras to an object by **wrapping it** in another object with the same interface.

**Everyday example:** a coffee with milk and caramel. Each extra goes on top of what you already have and adds to the price. It is still a coffee.

## The problem

A parking customer can add a car wash, EV charging, or both. With one class per combination:

```text
Parking
ParkingWithWash
ParkingWithCharging
ParkingWithWashAndCharging
```

Two extras need 4 classes, three need 8, and four need 16.

## The solution

Each extra is one class that **is** a service and also **has** a service inside it.

| Part | Job | Here |
|---|---|---|
| **Component** | the shared interface | `Service` |
| **Concrete component** | the basic thing being wrapped | `Parking` |
| **Decorator** | holds a component and has the same interface | `ServiceDecorator` |
| **Concrete decorators** | each adds one extra | `CarWash`, `EVCharging` |

```mermaid
classDiagram
    class Service {
        <<interface>>
        +cost() int
        +description() string
    }
    Service <|.. Parking
    Service <|.. ServiceDecorator
    ServiceDecorator *-- Service : wraps
    ServiceDecorator <|-- CarWash
    ServiceDecorator <|-- EVCharging
```

```cpp
#include <iostream>
#include <memory>
#include <string>
using namespace std;

// Component
class Service {
public:
    virtual ~Service() = default;
    virtual int cost() const = 0;
    virtual string description() const = 0;
};

// Concrete component
class Parking : public Service {
public:
    int cost() const override { return 40; }
    string description() const override { return "parking"; }
};

// Decorator: IS a Service and HAS a Service
class ServiceDecorator : public Service {
protected:
    unique_ptr<Service> inner;

public:
    explicit ServiceDecorator(unique_ptr<Service> s) : inner(move(s)) {}
};

// Concrete decorators
class CarWash : public ServiceDecorator {
public:
    using ServiceDecorator::ServiceDecorator;   // reuse the constructor
    int cost() const override { return inner->cost() + 100; }
    string description() const override { return inner->description() + " + wash"; }
};

class EVCharging : public ServiceDecorator {
public:
    using ServiceDecorator::ServiceDecorator;
    int cost() const override { return inner->cost() + 50; }
    string description() const override { return inner->description() + " + charging"; }
};

int main() {
    unique_ptr<Service> service = make_unique<Parking>();
    cout << service->description() << " = " << service->cost() << endl;

    service = make_unique<CarWash>(move(service));      // wrap it
    service = make_unique<EVCharging>(move(service));   // wrap it again
    cout << service->description() << " = " << service->cost() << endl;
}
```

Output:

```text
parking = 40
parking + wash + charging = 190
```

**How `cost()` works:** each layer asks the one inside it, then adds its own part.

```text
EVCharging.cost()  = CarWash.cost() + 50
CarWash.cost()     = Parking.cost() + 100
Parking.cost()     = 40
```

So the total is 40 + 100 + 50 = 190.

## Benefits

- **One class per extra,** not one per combination.
- **Mix freely** while the program runs.
- **Existing code stays the same:** `Parking` never changes.

## When to use it, and when not to

**Use it** when there are optional extras that can be combined, and each one adds to the result. Common examples are coffee or pizza toppings, and adding logging or caching around a service.

**Don't use it** when the extras are only prices. A list of extras that you add up is simpler. The pattern is worth it when each extra changes *behaviour*.

## Common mistakes

- **Forgetting to call `inner`.** Everything inside that layer is lost.
- **Not sharing the interface.** Then you can't wrap a wrapped object.
- **Ignoring the order.** Here the total is the same either way, but with "10% off" and "add 50" the order changes the result.

## Compared with others

- **Python's `@decorator`** wraps a function in another function. It is a similar idea, but the pattern wraps objects.
- **[Strategy](01-strategy.md)** *replaces* how a job is done. Decorator *adds* to it.

## Self-test

- Why does the decorator inherit from `Service`? → **so it can be used, and wrapped again, like any other service.**
- Why does it also hold a `Service`? → **to call the thing it wraps.**
- How many classes do you need to add three extras? → **three, one for each extra.**

## Interview one-liner

> Decorator adds behaviour to an object by wrapping it in another object with the same interface, which avoids a subclass for every combination.
