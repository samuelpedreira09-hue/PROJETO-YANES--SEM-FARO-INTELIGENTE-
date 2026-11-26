"use strict";

// Deve ser igual ao prefixo dos tópicos no firmware.
const PREFIXO = "senai/feira/samuel/onda-verde-01";
const TOPICO_STATUS = `${PREFIXO}/status`;
const TOPICO_COMANDO = `${PREFIXO}/comando`;
const LIMITE_RECENTE_MS = 4000;
const NOMES_CORES = ["Vermelho", "Amarelo", "Verde"];
const MODOS = new Set(["NORMAL", "ONDA_VERDE", "BLOQUEADO"]);

const elementos = {
  broker: document.getElementById("broker"),
  esp32: document.getElementById("esp32"),
  modo: document.getElementById("modo"),
  carros: document.getElementById("carros"),
  onda: document.getElementById("onda"),
  auto: document.getElementById("auto"),
  mensagem: document.getElementById("mensagem")
};

let cliente = null;
let ultimaMensagem = 0;
let ultimoEstado = null;

function marcarConexao(elemento, texto, classe) {
  elemento.innerHTML = `<span class="ponto"></span>${texto}`;
  elemento.classList.toggle("ok", classe === "ok");
  elemento.classList.toggle("erro", classe === "erro");
}

function dadosRecentes() {
  return ultimoEstado !== null && Date.now() - ultimaMensagem < LIMITE_RECENTE_MS;
}

function atualizarDisponibilidade() {
  const recente = dadosRecentes();
  const conectado = Boolean(cliente && cliente.connected);
  const bloqueado = recente && ultimoEstado.status === "BLOQUEADO";
  elementos.onda.disabled = !conectado || !recente || bloqueado;
  elementos.auto.disabled = !conectado || !recente || bloqueado;
  if (!ultimaMensagem) {
    marcarConexao(elementos.esp32, "Aguardando ESP32", "espera");
  } else if (recente) {
    marcarConexao(elementos.esp32, "ESP32 enviando dados", "ok");
  } else {
    marcarConexao(elementos.esp32, "ESP32 sem dados recentes", "erro");
  }
}

function atualizarSinal(letra, cor) {
  const sinal = document.getElementById(`sinal-${letra}`);
  sinal.querySelectorAll(".lampada").forEach(lampada => {
    lampada.classList.toggle("acesa", Number(lampada.dataset.cor) === cor);
  });
  sinal.setAttribute("aria-label", `Sinal ${letra.toUpperCase()}: ${NOMES_CORES[cor]}`);
  document.getElementById(`cor-${letra}`).textContent = NOMES_CORES[cor];
}

function validarEstado(valor) {
  return valor !== null && typeof valor === "object" &&
    Number.isInteger(valor.luzA) && valor.luzA >= 0 && valor.luzA <= 2 &&
    Number.isInteger(valor.luzB) && valor.luzB >= 0 && valor.luzB <= 2 &&
    Number.isInteger(valor.carros) && valor.carros >= 0 && valor.carros <= 128 &&
    MODOS.has(valor.status);
}

function receberEstado(topico, mensagem) {
  if (topico !== TOPICO_STATUS) return;
  let valor;
  try { valor = JSON.parse(mensagem.toString()); } catch { return; }
  if (!validarEstado(valor)) return;
  ultimoEstado = valor;
  ultimaMensagem = Date.now();
  atualizarSinal("a", valor.luzA);
  atualizarSinal("b", valor.luzB);
  elementos.modo.textContent = valor.status.replace("_", " ");
  elementos.carros.textContent = String(valor.carros);
  elementos.mensagem.textContent = valor.status === "BLOQUEADO"
    ? "Saída ocupada: comandos desabilitados até a liberação."
    : "Luzes e contagem confirmadas pela telemetria do ESP32.";
  atualizarDisponibilidade();
}

function enviarComando(texto) {
  if (!cliente || !cliente.connected || !dadosRecentes() || ultimoEstado.status === "BLOQUEADO") return;
  // QoS 0 e queueQoSZero=false: cliques offline não serão entregues depois.
  cliente.publish(TOPICO_COMANDO, texto, { qos: 0, retain: false }, erro => {
    elementos.mensagem.textContent = erro
      ? "Falha ao enviar o comando."
      : "Comando enviado; aguardando confirmação pela telemetria.";
  });
}

elementos.onda.addEventListener("click", () => enviarComando("FORCAR_ONDA_VERDE"));
elementos.auto.addEventListener("click", () => enviarComando("AUTO"));
setInterval(atualizarDisponibilidade, 250);

if (typeof mqtt === "undefined") {
  marcarConexao(elementos.broker, "Biblioteca MQTT indisponível", "erro");
  elementos.mensagem.textContent = "Verifique o acesso à internet para carregar o MQTT.js.";
} else {
  const idAleatorio = Math.random().toString(16).slice(2);
  cliente = mqtt.connect("wss://broker.hivemq.com:8884/mqtt", {
    clientId: `onda-verde-web-${Date.now().toString(16)}-${idAleatorio}`,
    clean: true,
    reconnectPeriod: 2000,
    queueQoSZero: false
  });
  cliente.on("connect", () => {
    marcarConexao(elementos.broker, "Navegador conectado ao broker", "ok");
    cliente.subscribe(TOPICO_STATUS, { qos: 0 });
    atualizarDisponibilidade();
  });
  cliente.on("reconnect", () => marcarConexao(elementos.broker, "Navegador reconectando ao broker", "espera"));
  cliente.on("close", () => {
    marcarConexao(elementos.broker, "Navegador desconectado do broker", "erro");
    atualizarDisponibilidade();
  });
  cliente.on("error", () => marcarConexao(elementos.broker, "Erro na conexão do navegador", "erro"));
  cliente.on("message", receberEstado);
}
