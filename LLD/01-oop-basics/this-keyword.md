# The `this` Keyword in C++

## One-line definition

`this` is a **pointer to the object the method was called on**.

## Why it exists

Every object has its own data, but all objects of a class share one copy of each method. So the method needs to know *whose* data to use. The compiler passes that in as a hidden pointer, `this`.

```cpp
class Fan {
    int speed = 1;

public:
    void setSpeed(int s) { speed = s; }   // really means: this->speed = s;
    int getSpeed() const { return speed; }
};
```

```cpp
Fan bedroom, kitchen;
bedroom.setSpeed(3);   // inside setSpeed, this == &bedroom
kitchen.setSpeed(5);   // inside setSpeed, this == &kitchen
```

You can picture `bedroom.setSpeed(3)` as `setSpeed(&bedroom, 3)`.

## `this` vs `*this`

| | What it is | Use it to |
|---|---|---|
| `this` | pointer to the object | reach a member (`this->speed`) or pass the object's address |
| `*this` | the object itself | return the object, or copy it |

`this` is a pointer, so members need `->`, not `.`.

## When you need it

Most of the time you can leave it out, because `speed` already means `this->speed`. These are the main cases where you write it.

### 1. A parameter has the same name as a member

```cpp
class Light {
    int brightness = 0;

public:
    void setBrightness(int brightness) {
        this->brightness = brightness;   // member = parameter
    }
    int getBrightness() const { return brightness; }
};
```

Without `this->`, `brightness = brightness` assigns the parameter to itself and the member never changes.

A constructor's initializer list doesn't need it. In `: vehicle(vehicle)`, the outer name is always the member and the inner one is the parameter.

### 2. Method chaining (the Builder pattern)

Return `*this` **by reference**, so that every call works on the same object.

```cpp
class PizzaBuilder {
    string size = "medium";
    bool cheese = false;

public:
    PizzaBuilder& setSize(string s) { size = move(s); return *this; }
    PizzaBuilder& addCheese()       { cheese = true;  return *this; }
    string build() const { return size + (cheese ? " with cheese" : ""); }
};
```

```cpp
string pizza = PizzaBuilder().setSize("large").addCheese().build();
```

If the return type were `PizzaBuilder` without the `&`, each call would return a copy.

### 3. Passing the current object to another object (the Observer pattern)

```cpp
class Display;

class Sensor {
    vector<Display*> displays;   // not owned

public:
    void subscribe(Display* d) { displays.push_back(d); }
    size_t count() const { return displays.size(); }
};

class Display {
public:
    explicit Display(Sensor& sensor) { sensor.subscribe(this); }   // "register me"
};
```

The sensor now holds a raw pointer, so the display must unsubscribe before it is destroyed. That is left out here to keep the example short.

### 4. Checking for self-assignment

```cpp
class Buffer {
    size_t size;
    unique_ptr<int[]> data;

public:
    explicit Buffer(size_t n) : size(n), data(make_unique<int[]>(n)) {}

    Buffer& operator=(const Buffer& other) {
        if (this == &other) return *this;   // a = a: nothing to do
        data = make_unique<int[]>(other.size);
        size = other.size;
        copy(other.data.get(), other.data.get() + size, data.get());
        return *this;
    }

    int& operator[](size_t i) { return data[i]; }
};
```

## `this` in `const` and `static` methods

| Method | Type of `this` in class `Fan` | Can it change members? |
|---|---|---|
| normal | `Fan*` | yes |
| `const` | `const Fan*` | no (except `mutable` members) |
| `static` | there is no `this` | no object to change |

A `static` method belongs to the class, not to one object, so it can't use `this` or touch normal members directly.

## Common mistakes

- **Writing `this.speed`.** It's a pointer, so use `this->speed`.
- **Forgetting the `&` when chaining.** Later calls then change a copy.
- **`shared_ptr<Fan>(this)`.** This makes a second, separate owner, and the object gets deleted twice. Inherit from `enable_shared_from_this<Fan>` and call `shared_from_this()` instead.
- **Keeping `this` after the object is gone.** This often happens when a lambda captures `[this]` and runs later.

## Compared with JavaScript and Python

| | C++ `this` | JavaScript `this` | Python `self` |
|---|---|---|---|
| What it is | pointer | reference | normal first parameter |
| Written as | `this->speed` | `this.speed` | `self.speed` |
| Can you leave it out? | usually | no | no |
| What decides it | the object, always | **how the function is called** | the object the method is called on |

JavaScript's `this` can get lost when you pass a method as a callback (`setTimeout(fan.start, 100)`). That can't happen in C++, where a method can't be called without an object.

## Self-test

- What does `return *this;` return? → **the current object** (a reference or a copy, depending on the return type).
- Why can't a `static` method use `this`? → **it isn't called on any object.**
- Is `this->` needed in `: vehicle(vehicle)`? → **no.**

## Interview one-liner

> `this` is a hidden pointer to the object a non-static method was called on. You use it to tell members from parameters, return the object for chaining, and pass the object to others.
