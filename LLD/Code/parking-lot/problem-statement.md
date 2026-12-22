# Parking Lot: Problem Statement (Version 1)

## The problem

Write a program for a small parking lot. Vehicles arrive, park in a free spot, and pay when they leave.

## Requirements

1. The lot has a fixed number of **bike spots** and **car spots**, chosen when the lot is created.
2. Every vehicle has a **number plate** and a **type** (bike or car).
3. A bike can only use a bike spot, and a car can only use a car spot.
4. When a vehicle arrives:
   - if a spot of its type is free, it parks and takes that spot
   - if not, it is turned away with a message
5. When a vehicle leaves:
   - its spot becomes free again
   - it pays **hours parked × hourly rate**
6. You can ask how many spots of each type are free.

| Vehicle | Rate per hour |
|---|---|
| Bike | 10 |
| Car | 20 |

## Rules for odd cases

- The same number plate can't be parked twice at the same time.
- If a vehicle that isn't parked tries to leave, show an error message and charge nothing.
- Hours are whole numbers, 1 or more. Anything else is rejected, and the vehicle stays parked.

## Keep it simple

- The hours come from the input when the vehicle leaves. No real clock.
- Read commands from standard input (`cin`) and print results to standard output (`cout`). No menus or prompts such as "Enter plate:".
- Keep everything in memory. No files or database.
- One file: `parkinglot.cpp`.

**Not in this version:** multiple floors, other vehicle types, payment methods, discounts, multiple threads.

## Input format

```text
<bikeSpots> <carSpots>
<N>
<command 1>
...
<command N>
```

- Line 1: the number of bike spots and car spots, each 0 or more.
- Line 2: `N`, the number of commands that follow.
- Then `N` lines, each with one of these commands:

| Command | Meaning |
|---|---|
| `PARK <type> <plate>` | A vehicle arrives. `<type>` is `BIKE` or `CAR`. |
| `LEAVE <plate> <hours>` | A vehicle leaves after `<hours>` hours. |
| `STATUS` | Show the free spots. |

You can trust the input's format: commands are spelled correctly in capitals, plates have no spaces, and `<hours>` is always a whole number. It can still be 0 or negative, which you must reject.

## Output format

Print exactly **one line per command**, in the same order, and nothing else.

| Command | Situation | Output |
|---|---|---|
| `PARK` | parked | `PARKED <plate>` |
| `PARK` | this plate is already parked | `ERROR ALREADY_PARKED <plate>` |
| `PARK` | no free spot of that type | `FULL <type>` |
| `LEAVE` | left | `PAID <plate> <fee>` |
| `LEAVE` | this plate isn't parked | `ERROR NOT_PARKED <plate>` |
| `LEAVE` | hours less than 1 | `ERROR INVALID_HOURS <plate>` |
| `STATUS` | always | `FREE BIKE <count> CAR <count>` |

**If two problems apply, print only the first one:**
- `PARK`: check `ALREADY_PARKED` before `FULL`.
- `LEAVE`: check `NOT_PARKED` before `INVALID_HOURS`.

## Example

**Input**

```text
1 2
13
PARK CAR KA-01
PARK CAR KA-02
STATUS
PARK CAR KA-03
PARK BIKE KA-04
LEAVE KA-01 3
STATUS
PARK CAR KA-03
PARK CAR KA-02
LEAVE KA-04 2
LEAVE KA-99 1
LEAVE KA-02 0
STATUS
```

**Output**

```text
PARKED KA-01
PARKED KA-02
FREE BIKE 1 CAR 0
FULL CAR
PARKED KA-04
PAID KA-01 60
FREE BIKE 0 CAR 1
PARKED KA-03
ERROR ALREADY_PARKED KA-02
PAID KA-04 20
ERROR NOT_PARKED KA-99
ERROR INVALID_HOURS KA-02
FREE BIKE 1 CAR 0
```

`KA-02` is still parked at the end, because its `LEAVE` was rejected.

## How to check your answer

Save the example input as `input.txt` and the example output as `expected.txt` next to your code, then run:

```bash
g++ -std=c++17 -Wall parkinglot.cpp -o parkinglot
./parkinglot < input.txt | diff - expected.txt && echo "All correct"
```

If something differs, `diff` shows the lines. Those starting with `<` are yours, and those starting with `>` are expected.

## Done when

- [ ] It compiles with no warnings: `g++ -std=c++17 -Wall parkinglot.cpp -o parkinglot`
- [ ] The output matches the example exactly

## Ground rule

Write it the first way that comes to mind. Don't use SOLID or design patterns, and don't plan for future features. The goal is working code, not neat code.

## My notes

Fill this in while coding:

- What was confusing?
- Which part am I unhappy with?
- Did I copy and paste anything?
