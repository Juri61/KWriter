// Run the offline reader against both generations of the CSV format.
const fs = require('node:fs');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const html = fs.readFileSync('docs/Power.html', 'utf8');
const element = () => ({value: '0', style: {}, append() {}, replaceChildren() {}, setAttribute() {}});
const context = {document: {getElementById: element, createElement: element}};
vm.runInNewContext(html.split('<script>')[1].split('</script>')[0], context);
for (const touch of [false, true, false]) {
    const csv = [
        'event,elapsed_ms,interval_ms,battery_pct,app_cpu_us,screen_area'+(touch?',touch_keys,touch_to_request_p95_us':''),
        'start,0,0,90,0,480000'+(touch?',0,':''),
        'stop,1000,1000,90,120,480000'+(touch?',5,32000':'')
    ].join('\n');
    context.render(csv);
    assert.equal(vm.runInContext('fields.some(([label]) => label === "触键")', context),touch);
}
console.log('Power CSV: 3 old/new reader checks passed');
