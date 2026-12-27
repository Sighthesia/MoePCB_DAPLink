import {
  WebGLRenderer,
  OrthographicCamera,
  Scene,
  Mesh,
  DoubleSide,
  MeshBasicMaterial,
  Group,
  HemisphereLight,
  DirectionalLight,
  MeshStandardMaterial,
} from "three";
import { GLTFLoader } from "three/examples/jsm/loaders/GLTFLoader.js";
export async function mount(canvas: HTMLCanvasElement, name: string) {
  const scene = new Scene(),
    pivot = new Group();
  const camera = new OrthographicCamera(-55, 55, 55, -55, 1, 400);
  camera.position.z = 150;
  const renderer = new WebGLRenderer({ canvas, antialias: true, alpha: true });
  renderer.setSize(1024, 1024, false);
  const light = new DirectionalLight(0xffffff, 2);
  light.position.set(-1, 2, 4);
  scene.add(pivot, light, new HemisphereLight(0xffffff, 0xe2edff, 2));
  const model = await new GLTFLoader()
    .loadAsync("./" + name + ".glb")
    .catch((e) => {
      renderer.dispose();
      throw e;
    });
  const root = model.scene;
  if (name === "Cirno") root.position.set(-28, -50, 0);
  root.traverse((o) => {
    if (!(o instanceof Mesh)) return;
    const mat = o.material as MeshStandardMaterial;
    mat.side = DoubleSide;
    if (mat.map) {
      o.material = new MeshBasicMaterial({ map: mat.map, side: DoubleSide });
      mat.dispose();
    }
  });
  pivot.add(root);
  function draw(degrees: number) {
    pivot.rotation.y = (degrees * Math.PI) / 180;
    renderer.render(scene, camera);
  }
  draw(0);
  return {
    draw,
    dispose() {
      root.traverse((o) => {
        if (o instanceof Mesh) {
          o.geometry.dispose();
          o.material.map?.dispose();
          o.material.dispose();
        }
      });
      renderer.dispose();
    },
  };
}
