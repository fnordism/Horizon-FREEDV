'use strict';

function notify(message) {
    if (window.wxHorizonMap) window.wxHorizonMap.postMessage(message);
}

let map;
let timeout;
function worldView() {
    map.fitBounds([[-180, -62], [180, 82]], {padding: 8, duration: 0});
}
window.worldView = worldView;

try {
    notify('map-status:local resources loaded');
    maplibregl.setWorkerUrl(new URL('maplibre-gl-csp-worker.js', location.href).href);
    map = new maplibregl.Map({
        container: 'map',
        style: 'https://tiles.openfreemap.org/styles/liberty',
        center: [0, 16],
        zoom: 1,
        maxZoom: 18,
        pitchWithRotate: false,
        dragRotate: false,
        attributionControl: {compact: false}
    });
    map.touchZoomRotate.disableRotation();
    map.addControl(new maplibregl.NavigationControl({showCompass: false}), 'top-right');
    let reported = false;
    map.on('error', event => {
        if (!reported) {
            reported = true;
            notify('map-status:' + String(event.error || 'Tile service unavailable'));
        }
    });

    timeout = setTimeout(() => notify('unavailable'), 18000);
    map.once('load', () => {
        clearTimeout(timeout);
        worldView();
        const empty = {type: 'FeatureCollection', features: []};
        map.addSource('horizon-grid', {type: 'geojson', data: empty});
        map.addLayer({id: 'horizon-grid', type: 'line', source: 'horizon-grid',
            paint: {'line-color': '#334f5d', 'line-opacity': 0.45, 'line-dasharray': [2, 3]}});
        const mufLegend = document.createElement('div');
        mufLegend.className = 'muf-legend';
        mufLegend.hidden = true;
        mufLegend.title = 'Observed digital propagation · HF+ DXView / NG0E';
        map.getContainer().appendChild(mufLegend);
        window.horizonMuf = (visible, opacity, caption, png) => {
            if (png) {
                const url = 'data:image/png;base64,' + png;
                const source = map.getSource('horizon-muf');
                if (source) source.updateImage({url});
                else {
                    map.addSource('horizon-muf', {type: 'image', url,
                        coordinates: [[-180, 85], [180, 85], [180, -85], [-180, -85]]});
                    map.addLayer({id: 'horizon-muf', type: 'raster', source: 'horizon-muf',
                        paint: {'raster-fade-duration': 0}}, 'horizon-route-line');
                }
            }
            if (map.getLayer('horizon-muf')) {
                map.setLayoutProperty('horizon-muf', 'visibility', visible && opacity ? 'visible' : 'none');
                map.setPaintProperty('horizon-muf', 'raster-opacity', opacity);
            }
            mufLegend.textContent = new TextDecoder().decode(Uint8Array.from(atob(caption), c => c.charCodeAt(0)));
            mufLegend.classList.toggle('ready', visible);
            mufLegend.hidden = !mufLegend.textContent;
        };
        map.addSource('horizon-route', {type: 'geojson', data: empty});
        map.addLayer({id: 'horizon-route-line', type: 'line', source: 'horizon-route',
            filter: ['==', ['geometry-type'], 'LineString'],
            paint: {'line-color': '#ffbd4b', 'line-width': 4}});
        map.addLayer({id: 'horizon-route-ends', type: 'circle', source: 'horizon-route',
            filter: ['==', ['geometry-type'], 'Point'],
            paint: {'circle-color': ['case', ['get', 'home'], '#ffbd4b', '#69e2d1'],
                'circle-radius': 6, 'circle-stroke-color': '#102a42', 'circle-stroke-width': 2}});
        map.addSource('horizon-spots', {type: 'geojson', data: empty});
        map.addLayer({id: 'horizon-spot-outlines', type: 'circle', source: 'horizon-spots',
            paint: {'circle-color': '#0e1929', 'circle-radius': ['case', ['get', 'selected'], 11, 8]}});
        map.addLayer({id: 'horizon-spots', type: 'circle', source: 'horizon-spots',
            paint: {'circle-color': ['case', ['has', 'hamDvColour'], ['to-color', ['get', 'hamDvColour']],
                ['case', ['get', 'tx'], ['case', ['get', 'onDial'], '#ffbd4b', '#ff9f6e'], '#69e2d1']],
                'circle-radius': ['case', ['get', 'selected'], 8, 6],
                'circle-stroke-color': '#e3faff',
                'circle-stroke-width': ['case', ['get', 'selected'], 2, 1]}});
        // Render callsigns with local fonts. Basemap font requests and symbol
        // collisions with place names must not hide the station labels.
        const labelOverlay = document.createElement('div');
        labelOverlay.className = 'station-label-overlay';
        map.getContainer().appendChild(labelOverlay);
        const positionHint = document.createElement('div');
        positionHint.className = 'position-hint';
        positionHint.hidden = true;
        positionHint.textContent = 'Select a station with a locator. The route also needs your own locator.';
        map.getContainer().appendChild(positionHint);
        const hoverLabel = new maplibregl.Popup({
            closeButton: false, closeOnClick: false, className: 'station-hover', offset: 10
        });
        const pskHover = new maplibregl.Popup({
            closeButton: false, closeOnClick: false, className: 'psk-hover', offset: 10
        });
        const diamond = document.createElement('canvas');
        diamond.width = diamond.height = 32;
        const pen = diamond.getContext('2d');
        pen.beginPath();
        pen.moveTo(16, 2);
        pen.lineTo(30, 16);
        pen.lineTo(16, 30);
        pen.lineTo(2, 16);
        pen.closePath();
        pen.fillStyle = '#8e1d2f';
        pen.strokeStyle = '#dd767b';
        pen.lineWidth = 2;
        pen.fill();
        pen.stroke();
        map.addImage('psk-diamond', pen.getImageData(0, 0, 32, 32), {pixelRatio: 2});
        map.addSource('horizon-psk', {type: 'geojson', data: empty});
        map.addLayer({id: 'horizon-psk', type: 'symbol', source: 'horizon-psk',
            layout: {'icon-image': 'psk-diamond', 'icon-allow-overlap': true, 'icon-ignore-placement': true}});
        const pskStatus = document.createElement('div');
        pskStatus.className = 'psk-status';
        pskStatus.hidden = true;
        map.getContainer().appendChild(pskStatus);
        const decodePsk = value => new TextDecoder().decode(Uint8Array.from(atob(value), c => c.charCodeAt(0)));
        window.horizonPsk = (spots, status) => {
            pskHover.remove();
            map.getSource('horizon-psk').setData({type: 'FeatureCollection', features: spots.map(spot => ({
                type: 'Feature', properties: {details: decodePsk(spot.details), call: spot.call ? decodePsk(spot.call) : ''},
                geometry: {type: 'Point', coordinates: [spot.lon, spot.lat]}
            }))});
            pskStatus.textContent = decodePsk(status);
            pskStatus.hidden = !pskStatus.textContent;
        };
        map.on('mousemove', 'horizon-psk', event => {
            hoverLabel.remove();
            const {x, y} = event.point;
            const nearby = map.queryRenderedFeatures([[x - 6, y - 6], [x + 6, y + 6]],
                {layers: ['horizon-psk', 'horizon-spots']});
            const calls = [...new Set(nearby.map(feature => feature.properties.call).filter(Boolean))];
            const details = event.features[0].properties.details;
            pskHover.setText(calls.length > 1 ? details + '\n' + calls.join(' · ') : details)
                .setLngLat(event.lngLat).addTo(map);
        });
        map.on('mouseleave', 'horizon-psk', () => pskHover.remove());
        let labelEntries = [];
        let hovered = [];
        function renderLabels() {
            const width = labelOverlay.clientWidth;
            const height = labelOverlay.clientHeight;
            const occupied = [];
            const center = map.getCenter().lng;
            for (const {spot, label, width: labelWidth, height: labelHeight} of labelEntries) {
                const lon = spot.lon + Math.round((center - spot.lon) / 360) * 360;
                const point = map.project([lon, spot.lat]);
                const gap = spot.selected ? 13 : 10;
                const rightX = point.x + gap;
                const leftX = point.x - labelWidth - gap;
                const leftFirst = rightX + labelWidth > width;
                const sides = leftFirst ? [leftX, rightX] : [rightX, leftX];
                const candidates = [point.y - labelHeight, point.y + 9].flatMap(top =>
                    sides.map(left => ({
                        x: Math.max(0, Math.min(width - labelWidth, left)),
                        y: Math.max(0, Math.min(height - labelHeight, top))
                    })));
                const position = candidates.find(({x, y}) =>
                    !occupied.some(box => x < box.right && x + labelWidth > box.x &&
                        y < box.bottom && y + labelHeight > box.y));
                const visible = position && point.x >= 0 && point.x <= width &&
                    point.y >= 0 && point.y <= height;
                label.style.visibility = visible ? 'visible' : 'hidden';
                if (visible) {
                    const {x, y} = position;
                    label.style.transform = `translate(${Math.round(x)}px,${Math.round(y)}px)`;
                    occupied.push({x, y, right: x + labelWidth, bottom: y + labelHeight + 2});
                }
            }
        }
        map.on('move', renderLabels);
        map.on('resize', renderLabels);
        map.on('mousemove', 'horizon-spots', event => {
            if (map.queryRenderedFeatures(event.point, {layers: ['horizon-psk']}).length) return;
            map.getCanvas().style.cursor = 'pointer';
            const {x, y} = event.point;
            const nearby = map.queryRenderedFeatures([[x - 6, y - 6], [x + 6, y + 6]],
                {layers: ['horizon-spots', 'horizon-psk']});
            const calls = [...new Set(nearby.map(({properties}) => properties.call).filter(Boolean))];
            if (calls.length === 1 && event.features[0].properties.last)
                calls[0] += '  ' + event.features[0].properties.last;
            if (calls.join(',') !== hovered.join(',')) {
                hovered = calls;
                hoverLabel.setText(calls.join(' · ')).setLngLat(event.lngLat).addTo(map);
            }
        });
        map.on('mouseleave', 'horizon-spots', () => {
            map.getCanvas().style.cursor = '';
            hovered = [];
            hoverLabel.remove();
        });
        map.on('click', 'horizon-spots', event => {
            const spots = [...new Map(event.features.map(feature =>
                [feature.properties.id, feature.properties])).values()];
            if (spots.length === 1) {
                notify('select:' + spots[0].revision + ':' + spots[0].id);
                return;
            }
            const list = document.createElement('div');
            const popup = new maplibregl.Popup().setLngLat(event.lngLat).setDOMContent(list).addTo(map);
            for (const spot of spots) {
                const button = document.createElement('button');
                button.textContent = spot.call;
                button.addEventListener('click', () => {
                    notify('select:' + spot.revision + ':' + spot.id);
                    popup.remove();
                });
                list.appendChild(button);
            }
        });
        const boundaries = map.getStyle().layers.filter(layer =>
            layer['source-layer'] === 'boundary').map(layer => layer.id);
        const gridLines = [];
        for (let lon = -180; lon < 180; lon += 30) gridLines.push([[lon, -85], [lon, 85]]);
        for (let lat = -60; lat <= 60; lat += 30) {
            for (let lon = -180; lon < 180; lon += 30) gridLines.push([[lon, lat], [lon + 30, lat]]);
        }
        const grid = {type: 'FeatureCollection', features: gridLines.map(coordinates =>
            ({type: 'Feature', properties: {}, geometry: {type: 'LineString', coordinates}}))};
        window.horizonUpdate = function(spots, gridVisible, borders, labels,
            route = [], origin = '', destination = '', recenter = false, region = null, view = 0, summary = '') {
            const ends = region ? [
                {lon: region[0], lat: region[1], call: destination + '  ' + region[3], home: false, selected: true}
            ] : view !== 0 && route.length >= 2 ? [
                {lon: route[0][0], lat: route[0][1], call: origin, home: true, selected: true},
                {lon: route.at(-1)[0], lat: route.at(-1)[1], call: destination, home: false, selected: true}
            ] : [];
            const routeFeatures = ends.map(end => ({type: 'Feature', properties: {home: end.home},
                geometry: {type: 'Point', coordinates: [end.lon, end.lat]}}));
            if (route.length >= 2)
                routeFeatures.unshift({type: 'Feature', properties: {},
                    geometry: {type: 'LineString', coordinates: route}});
            positionHint.hidden = view === 0 || ends.length > 0;
            positionHint.textContent = view === 2 ? 'Select a station with a locator.' :
                'Select a station with a locator. The route also needs your own locator.';
            map.getSource('horizon-route').setData({type: 'FeatureCollection', features: routeFeatures});
            map.getSource('horizon-spots').setData({type: 'FeatureCollection', features: spots.map(s => ({
                type: 'Feature', properties: s, geometry: {type: 'Point', coordinates: [s.lon, s.lat]}
            }))});
            map.getSource('horizon-grid').setData(gridVisible ? grid : empty);
            for (const layer of boundaries) map.setLayoutProperty(layer, 'visibility', borders ? 'visible' : 'none');
            const visible = spots.filter(spot => labels || spot.selected || spot.onDial)
                .sort((a, b) => Number(b.selected) - Number(a.selected) ||
                    Number(Boolean(b.onDial)) - Number(Boolean(a.onDial)) ||
                    Number(b.tx) - Number(a.tx) || a.call.localeCompare(b.call));
            labelOverlay.replaceChildren();
            const overview = view === 0 && summary && route.length > 1 ? [{
                lon: route[Math.floor(route.length / 2)][0],
                lat: route[Math.floor(route.length / 2)][1], call: summary, selected: false, tx: true
            }] : [];
            labelEntries = [...visible, ...ends, ...overview].map(spot => {
                const label = document.createElement('span');
                label.className = 'station-label' + (spot.selected ? ' selected' : spot.onDial ? ' on-dial' : spot.tx ? ' tx' : '');
                if (spot.hamDvColour) {
                    label.style.color = spot.hamDvColour;
                    label.style.outlineColor = spot.hamDvColour;
                    label.style.borderColor = spot.hamDvColour;
                }
                label.textContent = spot.call;
                labelOverlay.appendChild(label);
                return {spot, label};
            });
            for (const entry of labelEntries) {
                entry.width = entry.label.offsetWidth;
                entry.height = entry.label.offsetHeight;
            }
            map.resize();
            if (recenter) {
                if (region) {
                    map.jumpTo({center: region.slice(0, 2), zoom: region[2]});
                } else if (view !== 0 && route.length >= 2) {
                    const lon = route.map(point => point[0]);
                    const lat = route.map(point => point[1]);
                    map.fitBounds([[Math.min(...lon), Math.min(...lat)], [Math.max(...lon), Math.max(...lat)]],
                        {padding: 36, maxZoom: 9, duration: 0});
                } else {
                    worldView();
                }
            }
            renderLabels();
        };
        document.getElementById('loading').remove();
        notify('ready');
    });
} catch (error) {
    clearTimeout(timeout);
    notify('map-status:' + String(error));
    notify('unavailable');
}
