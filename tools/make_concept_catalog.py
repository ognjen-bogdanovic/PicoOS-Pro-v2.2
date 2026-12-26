#!/usr/bin/env python3
"""Build a PRIVATE draft from test Drive IDs; never publish without review."""
from pathlib import Path
import hashlib
ids=dict(line.split() for line in Path('store_content/concept-drive-ids.tsv').read_text().splitlines())
products=[
('Pico Slides','Presentation editor','Create up to 12 text slides, pick themes, present and save one deck. Does not open PPTX.','PicoSlides.pki','slides'),
('Pico Recipes','100 offline recipes','Search 100 simple English recipes by name, ingredient or preparation. Portions are approximate.','PicoRecipes.pki','recipes'),
('Pico Sheet','Simple spreadsheet','8 by 20 cells with integer formulas and references. Save one sheet to verified USB.','PicoSheet.pki','sheet'),
('Pico Calendar','Calendar and notes','Browse dates and save up to 64 date notes on USB.','PicoCalendar.pki','calendar'),
('Pico Music','Local WAV player','Play 16-bit mono or stereo PCM WAV files with supported audio hardware. MP3 and streaming are not supported.','PicoMusic.pki','music'),
('Pico Photos','Local picture viewer','View local PNG and JPEG images up to 12 megapixels and 8 MB, subject to available memory.','PicoPhotos.pki','photos'),
('Pico Clock','Clock, stopwatch and timer','Check the computer clock, run a stopwatch and set a countdown timer.','PicoClock.pki','clock'),
('Pico Translate','Online text translation','Text is sent to Google or MyMemory. Languages and quality vary; service limits apply. ASCII input or UTF-8 file import.','PicoTranslate.pki','translate'),
('Pico Cards','Notes and tasks','Keep up to 24 short note, task and idea cards. Save manually to USB.','PicoCards.pki','cards'),
('Pico Weather','Online weather','Current model data for ten preset cities from Open-Meteo. Internet required; city is sent to the provider.','PicoWeather.pki','weather'),
('Pico Flight','Arcade 3D flight','Take off and land at 24 named destinations with stylised, non-geographic scenery. Carry passengers and watch your speed.','PicoFlight.pki','flight'),
('Pico Pinball','Arcade pinball','Launch three balls and use flippers to score points.','PicoPinball.pki','pinball'),
('Mountain Rider','Downhill cycling','Ride three side-scrolling trails, jump over rocks and reach checkpoints.','MountainRider.pki','rider'),
('Deep Sea','Submarine maze','Explore a generated cave, collect five treasures and return before oxygen runs out.','DeepSea.pki','deepsea'),
('Pico Farm','Crops and harvests','Plant six crops, water them, advance days and sell the harvest. Save the farm on USB.','PicoFarm.pki','farm'),
('Space Delivery','Arcade space missions','Use thrust, avoid obstacles and dock slowly to deliver cargo on four routes.','SpaceDelivery.pki','delivery'),
('Tower Defender','Defend the route','Build three types of tower, upgrade or sell them and defend against ten waves.','TowerDefender.pki','tower'),
('Pico Bowling','Ten-frame bowling','Aim, time a roll and play ten frames with strike and spare scoring.','PicoBowling.pki','bowling'),
('Dungeon Escape','Maze adventure','Explore generated floors, find keys and avoid enemies.','DungeonEscape.pki','dungeon'),
('Pico Builder','Block building','Build an isometric 12 by 12 block world with five materials, undo and USB save.','PicoBuilder.pki','builder')]
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
old=Path('store_content/catalog.txt').read_text().splitlines()[1];rows=['PICO-STORE-1',old]
for name,sub,desc,pkg,pre in products:
 a=Path('store_content')/pkg;b=Path('store_content/previews')/(pre+'1.pss');c=Path('store_content/previews')/(pre+'2.pss')
 assert len(name)<32 and len(sub)<64 and len(desc)<144
 row=[name,sub,desc,str(a.stat().st_size),ids[pkg],sha(a),ids[b.name],sha(b),ids[c.name],sha(c)]
 assert all('|' not in x and '\n' not in x for x in row)
 rows.append('|'.join(row))
Path('store_content/concept-catalog.txt').write_text('\n'.join(rows)+'\n')
print('Prepared',len(rows)-1,'entries, private IDs only; do not publish without review')
