# Factory Pattern

## One-line definition

Put the decision of **which object to create** in one place.

**Everyday example:** at a coffee counter you say "latte" and get a latte. You don't need to know how it is made or which machine is used.

## The problem

The user types a payment method, and the program needs the matching object:

```cpp
unique_ptr<PaymentMethod> payment;
if (method == "CASH") payment = make_unique<CashPayment>();
else if (method == "UPI") payment = make_unique<UPIPayment>();
payment->pay(100);   // crashes if the name was mistyped
```

If this code is needed in three places, a new payment method means editing all three. Each place must also remember to handle a wrong name.

## The solution: a simple factory

One function takes a name and returns the right object.

```cpp
#include <iostream>
#include <memory>
#include <string>
using namespace std;

class PaymentMethod {
public:
    virtual ~PaymentMethod() = default;
    virtual void pay(int amount) = 0;
};

class CashPayment : public PaymentMethod {
public:
    void pay(int amount) override { cout << "CASH " << amount << endl; }
};

class UPIPayment : public PaymentMethod {
public:
    void pay(int amount) override { cout << "UPI " << amount << endl; }
};

// The factory: the only place that knows the class names
unique_ptr<PaymentMethod> createPayment(const string& method) {
    if (method == "CASH") return make_unique<CashPayment>();
    if (method == "UPI") return make_unique<UPIPayment>();
    return nullptr;   // unknown name
}

int main() {
    for (string method : {"UPI", "CASH", "UPPI"}) {
        auto payment = createPayment(method);
        if (payment == nullptr) {
            cout << "ERROR UNKNOWN_PAYMENT " << method << endl;
            continue;
        }
        payment->pay(100);
    }
}
```

Output:

```text
UPI 100
CASH 100
ERROR UNKNOWN_PAYMENT UPPI
```

**Isn't this still an `if` chain?** Yes, but there is only one, and it only creates objects. The rest of the program works with `PaymentMethod` and never sees `CashPayment` or `UPIPayment`.

## Three things called "factory"

| Name | What it is | How much to know |
|---|---|---|
| **Simple factory** | one function or class that picks what to create (the code above) | use this most of the time |
| **Factory Method** | a base class has a virtual `create()`, and each child class decides what to create | know the idea |
| **Abstract Factory** | one factory creates a whole matching family of objects | recognise the name |

The simple factory isn't one of the 23 patterns in the classic book, but it is often what people mean by "factory".

**Factory Method** in short:

```cpp
class PaymentCounter {
public:
    virtual ~PaymentCounter() = default;
    virtual unique_ptr<PaymentMethod> create() = 0;   // children decide

    void collect(int amount) { create()->pay(amount); }
};

class CashCounter : public PaymentCounter {
public:
    unique_ptr<PaymentMethod> create() override { return make_unique<CashPayment>(); }
};
```

## Benefits

- **One place to edit:** a new payment method is one new class and one new line in the factory.
- **One place for errors:** an unknown name is detected in the factory.
- **Less coupling:** other code depends on the interface, not on each class.

## When to use it, and when not to

**Use it** when the class depends on input or configuration, or when creating the object takes several steps.

**Don't use it** when you already know the class. `make_unique<CashPayment>()` is clear enough.

## Common mistakes

- **Not checking for `nullptr`** after calling the factory. The crash comes back.
- **Putting other work in the factory.** It should create the payment, not take it.
- **Returning a raw `new` pointer.** Return a `unique_ptr`, so it is clear who owns the object.

## Factory vs Strategy

They often work together: the **factory creates** the object, and **[Strategy](01-strategy.md) is how it is used** afterwards.

## Self-test

- What does the caller need to know? → **the name and the interface, not the class.**
- What should happen with an unknown name? → **a clear result the caller must handle, such as `nullptr` or an exception.**
- Where do you edit to add a `WALLET`? → **a new class, plus one line in the factory.**

## Interview one-liner

> A factory keeps object creation in one place, so the rest of the code depends on an interface and not on concrete classes.
