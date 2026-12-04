# GreenLight test and simulation images

A short screenshot gallery for discussing the project with the professor. The checkpoint measurements are dated **3 December 2026**.

[Download the PowerPoint deck](GreenLight-checkpoint-2026-12-03.pptx?raw=true)

The editable slide titles and speaker notes accompany real Linux SUMO GUI images and screenshots of the local test reports. The previews below can be viewed directly in GitHub without opening PowerPoint.

## Reading the results

- The matched **accelerated** traffic comparison changes from 1,119/1,224 to 1,224/1,224 arrivals after correcting the planner signal groups. It verifies traffic behavior.
- The **original nominal** timing campaign predates that correction. Three 600-second runs pass. The one-hour run records zero deadline misses and **two skipped gateway releases**, which remain unresolved.
- The GUI images come from a separate 600-simulated-second demonstration replay at time scale 0.03. All 124 vehicles arrive in that replay. These pictures are not nominal timing measurements.
- Controlled nominal timing validation after the signal fix remains pending. Finite VM measurements do not establish a hard real-time guarantee.

The full compact evidence and checksums are in [the saved checkpoint](../../../results/checkpoint_2026_12_03/README.md). Original screenshot inputs are in [images](images/), and [provenance.json](provenance.json) records the source commit and capture details.

## Simulation network

![Simulation network](previews/slide-1.png)

## Priority vehicles

![Priority vehicles](previews/slide-2.png)

## Traffic comparison

![Traffic comparison](previews/slide-3.png)

## Software and traffic checks

![Software and traffic checks](previews/slide-4.png)

## Original nominal timing observations

![Original nominal timing observations](previews/slide-5.png)
